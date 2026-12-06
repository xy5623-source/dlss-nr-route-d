// hook.dll -- DX12 Present hook that runs DLSS-NR (Vulkan runtime) on the backbuffer.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <tlhelp32.h>
#include "nr_frame.h"
#include "encode.h"        // the two per-pixel conversions, scalar and SSE2

static FILE *g_log;
static char g_log_path[MAX_PATH];
static void logf_(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    if (!g_log) {
        const char *p = getenv("NR_HOOK_LOG");
        if (p && *p) {
            strncpy_s(g_log_path, sizeof(g_log_path), p, _TRUNCATE);
        } else {
            char tmp[MAX_PATH];
            GetTempPathA(MAX_PATH, tmp);
            snprintf(g_log_path, sizeof(g_log_path), "%snr_hook.log", tmp);
        }
        g_log = fopen(g_log_path, "a");
    }
    if (g_log) { vfprintf(g_log, fmt, ap); fprintf(g_log, "\n"); fflush(g_log); }
    va_end(ap);
}

typedef HRESULT (WINAPI *PFN_CreateDXGIFactory2)(UINT, REFIID, void **);
typedef HRESULT (WINAPI *PFN_CreateDXGIFactory1)(REFIID, void **);
typedef HRESULT (WINAPI *PFN_CreateDXGIFactory)(REFIID, void **);
typedef HRESULT (WINAPI *PFN_D3D12CreateDevice)(IUnknown *, D3D_FEATURE_LEVEL, REFIID, void **);

static PFN_CreateDXGIFactory2 real_CreateDXGIFactory2;
static PFN_CreateDXGIFactory1 real_CreateDXGIFactory1;
static PFN_CreateDXGIFactory  real_CreateDXGIFactory;
static PFN_D3D12CreateDevice  real_D3D12CreateDevice;

// ---------------- vtable patching ----------------
#define VT_SLOTS 96
typedef struct { void **orig; void **copy; void *saved[VT_SLOTS]; } VTPatch;
static VTPatch g_vt[24];
static int g_vt_count;

static void *get_orig(void *obj, int slot) {
    void **vt = *(void ***)obj;
    for (int i = 0; i < g_vt_count; i++) if (g_vt[i].orig == vt) return g_vt[i].copy[slot];
    return vt[slot];
}

static int patch_vtable(void *obj, int slot, void *fn, void **old) {
    void **vt = *(void ***)obj;
    for (int i = 0; i < g_vt_count; i++) {
        if (g_vt[i].orig == vt) {
            if (old) *old = g_vt[i].saved[slot];
            if (g_vt[i].copy[slot] != fn) {
                if (!g_vt[i].saved[slot]) g_vt[i].saved[slot] = g_vt[i].copy[slot];
                g_vt[i].copy[slot] = fn;
            }
            *(void ***)obj = g_vt[i].copy;   // every object of this class must use the copy
            return 1;
        }
    }
    if (g_vt_count >= 24) return 0;
    void **copy = (void **)malloc(sizeof(void *) * VT_SLOTS);
    memcpy(copy, vt, sizeof(void *) * VT_SLOTS);
    if (old) *old = copy[slot];
    VTPatch *e = &g_vt[g_vt_count++];
    e->orig = vt; e->copy = copy;
    memset(e->saved, 0, sizeof(e->saved));
    e->saved[slot] = copy[slot];
    copy[slot] = fn;
    *(void ***)obj = copy;
    return 1;
}

// ---------------- inline export hooks ----------------
typedef struct { void *target; unsigned char saved[12]; } EXPORT_HOOK;
static CRITICAL_SECTION g_cs;
static int g_cs_ready;
static EXPORT_HOOK g_x_d3d12, g_x_f2, g_x_f1, g_x_f0;

static void write_jump(void *target, void *fn) {
    unsigned char code[12] = { 0x48, 0xB8 };
    *(void **)(code + 2) = fn;
    code[10] = 0xFF; code[11] = 0xE0;
    DWORD old;
    VirtualProtect(target, 12, PAGE_EXECUTE_READWRITE, &old);
    memcpy(target, code, 12);
    VirtualProtect(target, 12, old, &old);
}

static void install_export(EXPORT_HOOK *h, HMODULE mod, const char *name, void *fn) {
    if (!mod) return;
    h->target = (void *)GetProcAddress(mod, name);
    if (!h->target) { logf_("export %s not found", name); return; }
    memcpy(h->saved, h->target, 12);
    write_jump(h->target, fn);
    logf_("export %s at %p -> %p", name, h->target, fn);
}

static void enter_export(EXPORT_HOOK *h) {
    if (!h->target) return;
    EnterCriticalSection(&g_cs);
    DWORD old;
    VirtualProtect(h->target, 12, PAGE_EXECUTE_READWRITE, &old);
    memcpy(h->target, h->saved, 12);
    VirtualProtect(h->target, 12, old, &old);
    LeaveCriticalSection(&g_cs);
}

static void leave_export(EXPORT_HOOK *h, void *fn) {
    if (!h->target) return;
    write_jump(h->target, fn);
}

// ---------------- state ----------------
static ID3D12Device *g_dev;
static ID3D12CommandQueue *g_queue;
static IDXGISwapChain3 *g_swap;
static void *orig_Present;
static void *orig_Present1;
static void *orig_ExecuteCommandLists;
/* The queue's own entry points, captured when the queue was adopted -- before any overlay could
 * replace the object's vtable. Calling through lpVtbl on this queue is what produced the
 * 0xC0000005 with RTSS loaded: its vtable copy carried 0xFFFFFFFFFFFFFFFF in the slot our
 * submit used, so the call jumped to -1 (LOG 95). */
typedef HRESULT (STDMETHODCALLTYPE *PFN_ECL)(ID3D12CommandQueue *, UINT, ID3D12CommandList *const *);
typedef HRESULT (STDMETHODCALLTYPE *PFN_SIG)(ID3D12CommandQueue *, ID3D12Fence *, UINT64);
static PFN_ECL g_ecl;
static PFN_SIG g_sig;
/* Off by default: with the saved pointers the very first NR frame of the game never returns
 * from the readback mapping (measured 2026-10-30, even with RTSS killed, scalar decode too), so
 * the vtable path stays live. NR_QUEUE_PTRS=1 enables the saved-pointer path for experiments. */
static int g_queue_ptrs = -1;
static int queue_ptrs(void) {
    if (g_queue_ptrs < 0) { const char *q = getenv("NR_QUEUE_PTRS"); g_queue_ptrs = q && atoi(q) != 0; }
    return g_queue_ptrs;
}
static void queue_submit(UINT n, ID3D12CommandList *const *l) {
    if (queue_ptrs() && g_ecl) { g_ecl(g_queue, n, l); return; }
    g_queue->lpVtbl->ExecuteCommandLists(g_queue, n, l);
}
static void queue_signal(ID3D12Fence *f, UINT64 v) {
    if (queue_ptrs() && g_sig) { g_sig(g_queue, f, v); return; }
    g_queue->lpVtbl->Signal(g_queue, f, v);
}
static void *orig_CreateCommandQueue;
static void *orig_CreateSwapChainForHwnd;

static ID3D12CommandAllocator *g_alloc;
static ID3D12GraphicsCommandList *g_list;
static ID3D12Fence *g_fence;
static HANDLE g_event;
static UINT64 g_fv;
static ID3D12Resource *g_readback;   // READBACK buffer, w*h*4
static ID3D12Resource *g_readback_b; // NR_ASYNC: the other half of the double buffer
static int g_async;                  // NR_ASYNC: use the previous frame's readback (1 frame lag)
static int g_rb_slot;                // which readback this frame's copy goes into
static int g_rb_ready;               // a completed copy exists in the other slot
static double g_t_rb, g_t_rest;      // per-frame cost split: readback vs everything else
static double g_t_cp, g_t_enc;       // ... and inside "rest": compose/copies vs encode+upload
static double g_t_rb_last, g_t_nr_last;
static int g_t_frames;
static ID3D12Resource *g_upload;     // UPLOAD buffer, w*h*4
static unsigned char *g_upload_map;
static UINT g_w, g_h;
static DXGI_FORMAT g_fmt;

static nr_frame *g_nr;
static nr_frame_live *g_live;
static nr_frame_params g_params;
static nr_frame_live_settings g_settings;
static unsigned char *g_pixels;   // final BGRA sent to the GPU
static unsigned char *g_input;    // this frame as the game drew it
static unsigned char *g_output;   // NR (or residual-carried) result
static unsigned char *g_prev;     // previous frame's input, for the UI mask
static short *g_residual;         // out - in, carried on skipped frames
static int g_prev_valid;
static UINT g_frame_index;
static int g_every = 1;           // NR_EVERY: run the network every Nth frame
static int g_ui_mask = 1;         // NR_UI_MASK: give static pixels back unchanged
static int g_ui_thresh = 6;       // NR_UI_THRESH: levels of 255 that count as "moved"
static int g_ready;
static int g_stage;         // which phase of run_nr is executing, for the fault log
static int g_overlay_trace; // an overlay is in the chain: log every phase boundary
static int g_frames;
static int g_skip_frames;   // frames to leave untouched after a resize
static int g_disabled;      // a failed resize stops us touching the swapchain
static int g_restart_live;  // a resize tears the NR session down and opens it again
static double g_nr_ms;      // the network's own time over the last 60 frames
static int g_nr_runs;
static int g_nr_skipped;    // frames the static-frame reuse handed back untouched
static size_t g_ui_patched;  // pixels taken from the frame in the static-reuse path (UI updates)
static unsigned g_presents;   // every Present, including the ones the network skips
static int g_vt_reported;     // someone patched the Present slot over our hook
/* An overlay that arrives after this hook (RTSS waits 15 s before injecting) patches the same
 * vtable slot and chains into whatever was there -- us. Chaining is fine as long as nobody
 * points back at us, but a hook that saves *our* function as its own "original" produces a
 * cycle, and a cycle inside Present hangs the game with no log line to say why. Keep the DXGI
 * pointer captured before any such overlay existed, so a re-entry can still present once. */
static void *g_real_Present;
static void *g_real_Present1;
static __declspec(thread) int g_in_present;   // > 0 while this thread is inside my_Present
static LONG g_present_cycles;                 // times an overlay called back into us
static int g_queue_foreign;                   // a direct queue created after ours was adopted

/* F8 / F9 live switch (--- the A/B pair ---): F8 closes the open network and opens the other
 * one (HT <-> small) with the same env knobs, F9 takes DLSS-NR's hands off the frame without
 * closing anything. Both fire on the key's press edge, polled once per Present, so comparing
 * two settings is a keypress instead of a restart. */
static char g_model[16] = "ht";   // which network is open, as the log's blocks= decided it
static int  g_nr_off;             // F9: hand the frame back untouched
static int  g_switch_req;         // F8: do the reopen at the next safe point in the frame
static int  g_key_f8, g_key_f9;   // previous key state, to fire once per press

/* the module a function pointer lives in, for the hook log: "dxgi.dll", "RTSSHooks64.dll", ... */
static const char *module_of(void *fn) {
    static char name[MAX_PATH];
    HMODULE module = NULL;
    if (fn && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                 GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)fn, &module) && module
        && GetModuleFileNameA(module, name, MAX_PATH)) {
        char *slash = strrchr(name, '\\');
        return slash ? slash + 1 : name;
    }
    return "?";
}
static int g_trace_frames;    // stage lines for the first few frames, so a crash names its stage
static int g_prof;          // NR_PROFILE: per-pass device timestamps, logged every 60 frames
static int g_simd = 1;      // NR_SIMD: SSE2 versions of the R10 pack/unpack loops
static int g_ui_mix;        // per-pixel "keep the game's value where nothing moved": off,
                            // it makes moving skin flicker (LOG 23)
static int g_adapt = 1;     // NR_ADAPT: keep the frame rate up by running the network less
static int g_every_now = 1; // what the controller uses now (>= floor)
static int g_every_floor = 1;
static ULONGLONG g_window_start;
static int g_window_frames;
static int g_fence_pending; // last frame's copy may still be executing; wait before reusing
static int g_ui_hold = 4;   // frames to keep running after the picture stops moving:
                            // without it a menu alternated 4 ms / 25 ms frame times (LOG 21)
static unsigned g_last_change;  // frame index of the last frame that really changed
static ULONGLONG g_start_ms;  // when the hook came up: the frame log's own clock, for fps

// QueryPerformanceCounter in milliseconds: the hook's own measure of what NR costs.
static double now_ms(void) {
    LARGE_INTEGER c, f;
    QueryPerformanceCounter(&c);
    QueryPerformanceFrequency(&f);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

/* Debug dumps go to %TEMP%: a frame capture should not land in whatever directory this was
 * built in, and it should not depend on a path only the machine that wrote this file has. */
static void dump_bmp(const char *path, const unsigned char *bgra, UINT w, UINT h);
static void dump_temp(const char *name, const unsigned char *bgra, UINT w, UINT h) {
    char dir[MAX_PATH], path[MAX_PATH * 2];
    DWORD n = GetTempPathA(MAX_PATH, dir);
    if (!n || n >= MAX_PATH) return;
    _snprintf_s(path, sizeof path, _TRUNCATE, "%s%s", dir, name);
    dump_bmp(path, bgra, w, h);
}

static void dump_bmp(const char *path, const unsigned char *bgra, UINT w, UINT h) {
    FILE *f = fopen(path, "wb"); if (!f) return;
    int stride = w * 4, size = stride * h;
    unsigned char hdr[54] = { 'B','M' };
    *(int *)(hdr + 2) = 54 + size; *(int *)(hdr + 10) = 54; *(int *)(hdr + 14) = 40;
    *(int *)(hdr + 18) = (int)w; *(int *)(hdr + 22) = (int)h;
    *(short *)(hdr + 26) = 1; *(short *)(hdr + 28) = 32; *(int *)(hdr + 34) = size;
    fwrite(hdr, 1, 54, f);
    for (int y = (int)h - 1; y >= 0; y--) fwrite(bgra + (size_t)y * stride, 1, stride, f);
    fclose(f);
}

static void barrier(ID3D12Resource *r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b = { 0 };
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.pResource = r;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    g_list->lpVtbl->ResourceBarrier(g_list, 1, &b);
}

/* A fence that never signals means the GPU stalled or the device was removed. Waiting
 * forever freezes the game and ends in a driver timeout; five seconds is already far past a
 * healthy frame, so give up and let the game present its own picture from now on. */
static void set_stage(int s) {
    g_stage = s;
    if (g_overlay_trace && g_presents < 60) logf_("phase %d (present %u)", s, g_presents);
}
static void phase_trace_from_env(void) {
    const char *pt = getenv("NR_PHASE_TRACE");
    if (pt && atoi(pt) != 0) g_overlay_trace = 1;
}

/* NR_HOOK_BYTES=1: the first 12 bytes of the functions this hook calls through, twice, so an
 * overlay that inline-patches them after the fact is visible in the log. A vtable slot can read
 * as ours while the function behind it has been rewritten (RTSS does that, not a slot copy). */
static void log_hook_bytes(const char *tag) {
    static const char *names[3] = { "Present", "Present1", "ExecuteCommandLists" };
    void *fns[3] = { orig_Present, orig_Present1, (void *)g_ecl };
    for (int i = 0; i < 3; i++) {
        if (!fns[i]) { logf_("%s: %s none", tag, names[i]); continue; }
        const unsigned char *b = (const unsigned char *)fns[i];
        char hex[40]; int n = 0;
        for (int k = 0; k < 12; k++) n += snprintf(hex + n, sizeof hex - (size_t)n, "%02x", b[k]);
        logf_("%s: %s %p [%s] (%s)", tag, names[i], fns[i], hex, module_of(fns[i]));
    }
    if (g_queue) {
        void **vt = *(void ***)g_queue;
        logf_("%s: queue vtable %p slot10=%p (%s) slot9=%p (%s)", tag, (void *)vt, vt[10], module_of(vt[10]),
              vt[9], module_of(vt[9]));
    }
}

static void wait_fence(void) {
    /* release_buffers() (a resize does it) frees the fence; anything still asking to wait for
     * the previous frame's copy-back must not dereference it -- that was a 0xC0000005 that
     * silently turned DLSS-NR off for the rest of the process on the first ResizeBuffers. */
    if (!g_fence || !g_queue) { g_fence_pending = 0; return; }
    g_fv++;
    queue_signal(g_fence, g_fv);
    if (g_fence->lpVtbl->GetCompletedValue(g_fence) < g_fv) {
        g_fence->lpVtbl->SetEventOnCompletion(g_fence, g_fv, g_event);
        double t0 = now_ms();
        DWORD w = WaitForSingleObject(g_event, 5000);
        double waited = now_ms() - t0;
        if (w != WAIT_OBJECT_0) {
            logf_("fence %llu did not signal in 5 s: turning NR off (device removed or GPU stalled)"
                  " [queue=%p overlay=%d]", (unsigned long long)g_fv, (void *)g_queue, g_vt_reported);
            g_disabled = 1;
        } else if (waited > 250.0) {
            /* a healthy wait is well under a frame; a long one is the first sign that another
             * queue or an overlay is holding the GPU, and it is worth a line before it turns
             * into the 5 s case above */
            logf_("fence %llu waited %.0f ms (queue=%p overlay=%d)", (unsigned long long)g_fv,
                  waited, (void *)g_queue, g_vt_reported);
        }
    }
}

static void release_buffers(void) {
    if (g_upload) { g_upload_map = NULL; g_upload->lpVtbl->Release(g_upload); g_upload = NULL; }
    if (g_readback) { g_readback->lpVtbl->Release(g_readback); g_readback = NULL; }
    if (g_readback_b) { g_readback_b->lpVtbl->Release(g_readback_b); g_readback_b = NULL; }
    g_rb_ready = 0; g_rb_slot = 0;
    if (g_list) { g_list->lpVtbl->Release(g_list); g_list = NULL; }
    if (g_alloc) { g_alloc->lpVtbl->Release(g_alloc); g_alloc = NULL; }
    if (g_fence) { g_fence->lpVtbl->Release(g_fence); g_fence = NULL; }
    if (g_event) { CloseHandle(g_event); g_event = NULL; }
    free(g_pixels);   g_pixels = NULL;
    free(g_input);    g_input = NULL;
    free(g_output);   g_output = NULL;
    free(g_prev);     g_prev = NULL;
    free(g_residual); g_residual = NULL;
    g_prev_valid = 0;
    g_ready = 0;
}

/* Opening the runtime is the expensive part of start-up: the Vulkan device, the weights,
 * the resident pipelines -- 44-106 ms measured on the B580, and the device is the bulk of it
 * (bridge_open.exe, LOG 78). It used to run on the first Present, so it landed on a frame.
 * It is started instead as soon as the game has made its own Direct3D 12 queue: with the
 * game's device already alive the Vulkan device costs 44-55 ms against 74-106 alone, and the
 * work overlaps the loading screen. The first Present waits on the event, so the worst case
 * is the old behaviour. */
/* Close the open session: the live session first, then the weights. The next frame has to
 * run the network instead of reusing a residual that came from the other model. */
static void close_model(void) {
    if (g_live) { nr_frame_live_close(g_live); g_live = NULL; }
    if (g_nr) { nr_frame_close(g_nr); g_nr = NULL; }
    g_restart_live = 0;
    g_prev_valid = 0;
}

/* Open one network and apply the env knobs to it. NR_MODEL picks the network: "small" swaps in
 * NR_WEIGHTS_SMALL (31 blocks); "ht" or unset is NR_WEIGHTS. The library reads the depth from
 * the file, so the model name is only a path selector -- the log's blocks= says which one
 * really opened. Returns 1 when the live session came up. */
static int open_model(const char *model) {
    {
        close_model();
        const char *wpath = getenv("NR_WEIGHTS");
        {
            /* not "small": the Windows headers keep that as a macro, the old char typedef */
            const char *small_path = getenv("NR_WEIGHTS_SMALL");
            if (model && !_stricmp(model, "small")) {
                if (small_path && small_path[0]) wpath = small_path;
                else logf_("NR_MODEL=small but no NR_WEIGHTS_SMALL: falling back to NR_WEIGHTS");
            } else if (model && model[0] && _stricmp(model, "ht")) {
                logf_("NR_MODEL=%s is not a model this build knows; using NR_WEIGHTS", model);
            }
        }
        if (!wpath) { logf_("no NR_WEIGHTS: DLSS-NR is off for this process"); return 0; }
        g_nr = nr_frame_open(wpath);
        if (!g_nr) { logf_("NR open failed: %s", nr_frame_error()); return 0; }
        g_live = nr_frame_live_open(g_nr);
        if (!g_live) logf_("NR live session failed: %s", nr_frame_error());
        { const char *pf = getenv("NR_PROFILE"); g_prof = pf && atoi(pf) != 0; }
        if (g_prof) { nr_frame_profile(1); logf_("profile: per-pass timestamps on"); }
        nr_frame_defaults(&g_params);
        nr_frame_live_defaults(&g_settings);
        /* the temporal cap is the weights' (HT 0.7397, SMALL 0.7671), not a constant */
        { float blend = 0.0f; if (!nr_frame_blend_scale(g_nr, &blend)) g_params.blend_scale = blend; }
        /* NR_MIN_EXTENT: the floor the network is padded up to (the library's default is the
         * vendor's 320). At 1280x720 scale 0.4 the picture is 512x288, which the floor lifts to
         * 512x320 -- 11% of the work is mirror padding. Lowering the floor only pays once the
         * scaled side is under it: 0.35 -> 448x252 becomes 448x256 instead of 448x320, 30% less
         * work than the 0.4 default (tools/geom_probe.exe prints the whole table). */
        { const char *me = getenv("NR_MIN_EXTENT");
          if (me && me[0]) {
              int v = atoi(me);
              if (v >= 128) g_params.min_extent = v;
              else logf_("NR_MIN_EXTENT=%d is below the graph's floor of 128; keeping %d", v, g_params.min_extent);
          }
        }
        /* NR_INTENSITY: how much of the model's picture goes into the frame (the library's
         * default is 1.0, the notes' daemon uses 0.4). It is composition, post-network, so it
         * costs nothing; what it buys is a softer effect that is harder to spot. */
        { const char *it = getenv("NR_INTENSITY");
          if (it && it[0]) {
              float v = (float)atof(it);
              if (v < 0.0f) v = 0.0f;
              if (v > 2.0f) v = 2.0f;
              g_params.intensity = v;
          }
        }
        /* NR_DETAIL / NR_COLOUR: how the change is split into fine detail (pores, hair, grain)
         * and broad tone/colour (nr_frame_params.detail_strength / colour_strength, 1 = the
         * model's own). The library keeps them in ONE fused pass only while both are exactly 1
         * (nr_frame.c: "fused = detail == 1 && colour == 1"); moving either takes the unfused
         * path, which costs one full-frame blur. So this knob is not free and LOG 98 measures it.
         * colour_strength=0 is the interesting one: it keeps the detail and drops the pass's tone
         * shift, which is what the 0.0.3 notes use instead of lowering intensity globally. */
        { const char *dv = getenv("NR_DETAIL");
          if (dv && dv[0]) { float v = (float)atof(dv); if (v < 0) v = 0; if (v > 2) v = 2;
                             g_params.detail_strength = v; } }
        { const char *cv = getenv("NR_COLOUR");
          if (cv && cv[0]) { float v = (float)atof(cv); if (v < 0) v = 0; if (v > 2) v = 2;
                             g_params.colour_strength = v; } }
        /* NR_HOLD: the floor under the temporal gate where the game handed back the same pixel
         * (0-1). It goes in the SETTINGS, not the params: nr_frame_live_run overwrites
         * params.hold from settings.hold every frame (nr_frame.c: "p.hold = history_previous ?
         * s.hold : 0"), so writing the param looked like a knob and did nothing. */
        { const char *hv = getenv("NR_HOLD");
          if (hv && hv[0]) { float v = (float)atof(hv); if (v < 0) v = 0; if (v > 1) v = 1;
                             g_settings.hold = v; } }
        /* NR_STYLE: the vendor's four profiles differ only in the style the network is asked
         * for (normalized_style) and, for natural/cinematic, in the colour grade the library
         * then applies -- style 2 is "saturation -15 %" times clamp(local_tone, 0, 1). The
         * forward pass is the same size, so this is a look, not a cost. */
        { const char *st = getenv("NR_STYLE");
          if (st && st[0]) {
              if (!_stricmp(st, "cinematic")) g_params.normalized_style = 2.0f / 128.0f;
              else if (!_stricmp(st, "natural")) g_params.normalized_style = 1.0f / 128.0f;
              else if (!_stricmp(st, "neutral")) {
                  g_params.normalized_style = 0.0f; g_params.local_tone = 0.0f; g_params.local_structure = 0.0f;
              } else if (!_stricmp(st, "standard")) { /* the library defaults are standard */ }
              else logf_("NR_STYLE=%s is not standard/natural/cinematic/neutral; using standard", st);
          }
        }
        const char *sc = getenv("NR_SCALE");
        if (sc) g_settings.render_scale = (float)atof(sc);
        /* NR_TEMPORAL: the history's confidence, 0 turns the history off. Everything else in the
         * temporal path (cut_limit, hold, release in params) only matters while it is on; the
         * question this answers is whether carrying a history costs time per call. */
        { const char *tp = getenv("NR_TEMPORAL");
          if (tp && tp[0]) {
              float v = (float)atof(tp);
              if (v < 0.0f) v = 0.0f;
              if (v > 1.0f) v = 1.0f;
              g_settings.temporal = v;
          }
        }
        const char *ev = getenv("NR_EVERY");
        if (ev) g_every = atoi(ev) > 0 ? atoi(ev) : 1;
        g_every_floor = g_every > 0 ? g_every : 1;
        g_every_now = g_every_floor;
        { const char *ad = getenv("NR_ADAPT"); if (ad) g_adapt = atoi(ad) != 0; }
        const char *um = getenv("NR_UI_MASK");
        if (um) g_ui_mask = atoi(um);
        const char *ut = getenv("NR_UI_THRESH");
        if (ut) g_ui_thresh = atoi(ut);
        const char *uh = getenv("NR_UI_HOLD");
        if (uh) g_ui_hold = atoi(uh) >= 0 ? atoi(uh) : g_ui_hold;
        const char *mx = getenv("NR_UI_MIX");
        if (mx) g_ui_mix = atoi(mx) != 0;
        { const char *si = getenv("NR_SIMD"); if (si) g_simd = atoi(si) != 0; }
        logf_("NR open runtime=%s model=%s blocks=%d weights=%zu blend=%.6f scale=%.2f every=%d ui_mask=%d thresh=%d hold=%d style=%s min_extent=%d temporal=%.2f intensity=%.2f detail=%.2f colour=%.2f thold=%.2f",
              nr_frame_runtime(), nr_frame_blocks(g_nr) == 31 ? "small" : "ht",
              nr_frame_blocks(g_nr), nr_frame_weights_count(g_nr), g_params.blend_scale,
              g_settings.render_scale, g_every, g_ui_mask, g_ui_thresh, g_ui_hold,
              g_params.normalized_style > 1.5f / 128.0f ? "cinematic"
            : g_params.normalized_style > 0.5f / 128.0f ? "natural" : "standard",
              g_params.min_extent, g_settings.temporal, g_params.intensity,
              g_params.detail_strength, g_params.colour_strength, g_settings.hold);
        logf_("  ui mix=%d (per-pixel keep-raw; off by default, it flickers skin)", g_ui_mix);
        logf_("  input_view env=%s", getenv("NR_INPUT_VIEW") ? getenv("NR_INPUT_VIEW") : "(unset)");
        strncpy_s(g_model, sizeof g_model, nr_frame_blocks(g_nr) == 31 ? "small" : "ht", _TRUNCATE);
    }
    return g_live != NULL;
}

/* the start-up entry point: open whatever NR_MODEL asked for, once */
static int open_nr(void) {
    if (g_nr) return g_live != NULL;
    return open_model(getenv("NR_MODEL"));
}

static HANDLE g_warm_done;      /* set once the background open has finished */
static int    g_warm_nag;       /* the "still opening" line is logged once, not per frame */
static LONG   g_warm_started;

static DWORD WINAPI warm_open_thread(LPVOID unused) {
    (void)unused;
    double t0 = now_ms();
    int ok = open_nr();
    logf_("warm: NR opened ahead of the first Present in %.1f ms (live=%d)", now_ms() - t0, ok);
    if (g_warm_done) SetEvent(g_warm_done);
    return 0;
}

static void start_warm_open(void) {
    /* NR_WARM=0 turns the background open off, which is the A/B switch: with it off the
     * open happens on the first Present, exactly as it did before LOG 79. */
    { const char *w = getenv("NR_WARM"); if (w && atoi(w) == 0) return; }
    if (InterlockedExchange(&g_warm_started, 1)) return;
    g_warm_done = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (g_warm_done) CreateThread(NULL, 0, warm_open_thread, NULL, 0, NULL);
}

static int init_once(ID3D12Resource *bb, UINT w, UINT h, DXGI_FORMAT fmt) {
    /* The runtime may already be open: start_warm_open() kicked it off when the game made
     * its Direct3D 12 queue, so the device is built under the loading screen rather than on
     * this frame. If it is still going, hand this frame back untouched and try again on the
     * next one -- a purged-cache open costs 253 ms here (measured), and blocking a present on
     * it stalls the frame by 375-391 ms, which is worse than a few frames without NR.
     * This sits before GetDesc/release/logf on purpose: mid-function it re-printed "init: bb"
     * once per frame for the whole warm window. */
    if (g_warm_done && WaitForSingleObject(g_warm_done, 0) == WAIT_TIMEOUT) {
        if (!g_warm_nag) {
            logf_("NR is still opening in the background; frames go out untouched until it is done");
            g_warm_nag = 1;
        }
        return 0;
    }
    D3D12_RESOURCE_DESC bd; memset(&bd, 0, sizeof(bd)); bb->lpVtbl->GetDesc(bb, &bd);
    if (g_fence && g_queue) wait_fence();   // never release a list the GPU is still running
    release_buffers();
    logf_("init: bb %ux%u fmt=%d", w, h, (int)fmt);
    D3D12_HEAP_PROPERTIES hp = { 0 };
    D3D12_RESOURCE_DESC rb = { 0 };
    rb.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rb.Width = (UINT64)w * h * 4; rb.Height = 1; rb.DepthOrArraySize = 1; rb.MipLevels = 1;
    rb.SampleDesc.Count = 1; rb.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    hp.Type = D3D12_HEAP_TYPE_READBACK;
    {
        HRESULT h1 = g_dev->lpVtbl->CreateCommittedResource(g_dev, &hp, D3D12_HEAP_FLAG_NONE, &rb,
                D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&g_readback);
        if (FAILED(h1)) {
            logf_("readback buffer failed hr=0x%08lx reason=0x%08lx size=%ux%u",
                  (unsigned long)h1, (unsigned long)g_dev->lpVtbl->GetDeviceRemovedReason(g_dev), w, h);
            if (h1 == 0x887A0005) {   // device removed: stop touching the swapchain for good
                g_disabled = 1;
                release_buffers();
            }
            return 0;
        }
    }
    /* NR_ASYNC: the readback the network uses is the previous frame's, so this frame's copy
     * never has to be waited for. Costs one frame of latency; measured before it is default. */
    g_async = 0;
    { const char *as = getenv("NR_ASYNC"); if (as) g_async = atoi(as) != 0; }
    if (g_async) {
        hp.Type = D3D12_HEAP_TYPE_READBACK;
        if (FAILED(g_dev->lpVtbl->CreateCommittedResource(g_dev, &hp, D3D12_HEAP_FLAG_NONE, &rb,
                D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void **)&g_readback_b))) {
            logf_("second readback failed; NR_ASYNC off");
            g_async = 0;
        }
        g_rb_slot = 0; g_rb_ready = 0;
    }
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    if (FAILED(g_dev->lpVtbl->CreateCommittedResource(g_dev, &hp, D3D12_HEAP_FLAG_NONE, &rb,
            D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void **)&g_upload))) {
        logf_("upload buffer failed"); return 0;
    }
    D3D12_RANGE rr = { 0, 0 };
    g_upload->lpVtbl->Map(g_upload, 0, &rr, (void **)&g_upload_map);
    if (FAILED(g_dev->lpVtbl->CreateCommandAllocator(g_dev, D3D12_COMMAND_LIST_TYPE_DIRECT,
            &IID_ID3D12CommandAllocator, (void **)&g_alloc))) { logf_("alloc failed"); return 0; }
    if (FAILED(g_dev->lpVtbl->CreateCommandList(g_dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_alloc,
            NULL, &IID_ID3D12GraphicsCommandList, (void **)&g_list))) { logf_("list failed"); return 0; }
    g_list->lpVtbl->Close(g_list);
    if (FAILED(g_dev->lpVtbl->CreateFence(g_dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence,
            (void **)&g_fence))) { logf_("fence failed"); return 0; }
    g_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!g_start_ms) g_start_ms = GetTickCount64();

    if (!g_nr) open_nr();
    g_pixels = (unsigned char *)malloc((size_t)w * h * 4);
    g_input = (unsigned char *)malloc((size_t)w * h * 4);
    g_output = (unsigned char *)malloc((size_t)w * h * 4);
    g_prev = (unsigned char *)malloc((size_t)w * h * 4);
    g_residual = (short *)malloc((size_t)w * h * 3 * sizeof(short));
    g_prev_valid = 0;
    g_w = w; g_h = h; g_fmt = fmt;
    g_ready = 1;
    return 1;
}

// ---------------- Present ----------------
/* Overlays hook Present the same way this does, and RTSS turned out to hang the game on our
 * first backbuffer copy (LOG 22: NR open, then nothing, process frozen, driver timeout).
 * Rather than fight for the same slot, stay off and say which overlay is in the way. */
static const char *overlay_present(void) {
    static const char *known[] = { "RTSSHooks64.dll", "RTSSHooks.dll", "GameOverlayRenderer64.dll",
                                   "DiscordHook64.dll", "DiscordHook.dll", "nvspcap64.dll" };
    for (int i = 0; i < (int)(sizeof known / sizeof known[0]); i++)
        if (GetModuleHandleA(known[i])) return known[i];
    return NULL;
}

/* Is there a file behind this network? NR_WEIGHTS_SMALL for "small", NR_WEIGHTS otherwise. The
 * switch asks this BEFORE it closes anything: with the small file unset, F8 used to log
 * "reopening as small", fall back to the HT file inside open_model, and end up at "ht -> ht" --
 * a reopen that cost 66 ms and changed nothing, reported as if it had worked (LOG 89). */
static const char *model_weights(const char *model) {
    const char *small_path = getenv("NR_WEIGHTS_SMALL");
    const char *wpath = getenv("NR_WEIGHTS");
    if (model && !_stricmp(model, "small")) return (small_path && small_path[0]) ? small_path : NULL;
    return (wpath && wpath[0]) ? wpath : NULL;
}

/* F8: close the open network and open the other one with the same knobs. Costs one reopen
 * (18-66 ms measured), which is the point -- the frame after it is the other network. Like the
 * layer's hotkey (NR-实战笔记 §3.4) it answers with a beep, so the person pressing it does not
 * have to read the log to know whether it took. */
static void do_switch(const char *want) {
    char from[16];
    strncpy_s(from, sizeof from, g_model, _TRUNCATE);
    const char *target = (want && want[0]) ? want : (!strcmp(from, "small") ? "ht" : "small");
    if (!_stricmp(target, from)) {   /* the trigger file can ask for the network already open */
        logf_("switch: already on %s -- nothing to do", from);
        Beep(880, 40);
        return;
    }
    if (!model_weights(target)) {
        logf_("switch: ignored -- %s has no file (set %s); nothing was reopened",
              target, !_stricmp(target, "small") ? "NR_WEIGHTS_SMALL" : "NR_WEIGHTS");
        Beep(300, 120);
        return;
    }
    int before = g_nr ? nr_frame_blocks(g_nr) : 0;
    double t0 = now_ms();
    int ok = open_model(target);
    int after = g_nr ? nr_frame_blocks(g_nr) : 0;
    logf_("switch: %s -> %s in %.0f ms (blocks %d -> %d, live=%d)", from, g_model, now_ms() - t0,
          before, after, ok);
    if (ok && before == after)
        logf_("switch: both paths opened the same network (%d blocks) -- check NR_WEIGHTS(_SMALL)", after);
    Beep(ok ? 880 : 300, ok ? 60 : 120);
}

/* A file is the scriptable form of the same switch: write "ht", "small", "off" or "on" into
 * NR_SWITCH_FILE and the next frame acts on it, then deletes the file so one write is one
 * switch. The hotkeys stay for a person at the keyboard; this is for scripts and for testing
 * without synthesising key presses. */
static char g_want[16];

static void poll_trigger_file(void) {
    const char *path = getenv("NR_SWITCH_FILE");
    if (!path || !path[0]) return;
    static ULONGLONG last;
    ULONGLONG now = GetTickCount64();
    if (last && now - last < 400) return;
    last = now;
    FILE *f = fopen(path, "r");
    if (!f) return;
    char cmd[32] = { 0 };
    if (fgets(cmd, sizeof cmd, f)) {
        size_t n = strlen(cmd);
        while (n && (cmd[n-1] == '\n' || cmd[n-1] == '\r' || cmd[n-1] == ' ')) cmd[--n] = 0;
    }
    fclose(f);
    DeleteFileA(path);
    if (!cmd[0]) return;
    logf_("switch: trigger file said \"%s\"", cmd);
    if (!_stricmp(cmd, "off")) g_nr_off = 1;
    else if (!_stricmp(cmd, "on")) g_nr_off = 0;
    else if (!_stricmp(cmd, "ht") || !_stricmp(cmd, "small")) {
        strncpy_s(g_want, sizeof g_want, cmd, _TRUNCATE);
        g_switch_req = 1;
    } else logf_("switch: \"%s\" is not ht/small/off/on", cmd);
}

/* Polled once per Present: GetAsyncKeyState needs no window and no message loop, and a
 * keypress is an edge, so the latch keeps one press from firing every frame. */
static void poll_hotkeys(void) {
    static int announced;
    if (!announced && g_ready) {
        announced = 1;
        logf_("switch: F8 = HT<->small (reopen), F9 = DLSS-NR off/on; polled every Present");
    }
    poll_trigger_file();
    int f8 = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
    if (f8 && !g_key_f8) {
        /* do_switch decides and says what happened; announcing the target here made the log
         * claim a switch that a missing NR_WEIGHTS_SMALL could silently undo. */
        g_want[0] = 0;   /* flip */
        g_switch_req = 1;
    }
    g_key_f8 = f8;
    int f9 = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
    if (f9 && !g_key_f9) {
        g_nr_off = !g_nr_off;
        logf_("switch: F9 -- DLSS-NR %s", g_nr_off ? "OFF (frames go out untouched)" : "ON");
    }
    g_key_f9 = f9;
}

static HRESULT STDMETHODCALLTYPE my_Present(IDXGISwapChain *self, UINT sync, UINT flags);
static HRESULT STDMETHODCALLTYPE my_Present1(IDXGISwapChain1 *self, UINT sync, UINT flags,
                                             const DXGI_PRESENT_PARAMETERS *p);

/* Put this hook back in front of the chain, over whatever owns the slot now. The point is to be
 * OUTER than the overlay: the frame is read and composed first, then the overlay draws its OSD on
 * top of the result, so the readout stays crisp and the network sees the game's own frame. If the
 * overlay's hook saved ours as its "original", its call comes back to my_Present, which the
 * re-entry guard turns into a single DXGI Present instead of a recursion. */
static void reassert_present_hook(IDXGISwapChain *self) {
    void *old = NULL;
    patch_vtable(self, 8, (void *)my_Present, &old);
    if (old && old != (void *)my_Present) {
        orig_Present = old;
        logf_("re-asserted Present over %p (%s): this hook is now OUTER", old, module_of(old));
    }
    patch_vtable(self, 22, (void *)my_Present1, &old);
    if (old && old != (void *)my_Present1) {
        orig_Present1 = old;
        logf_("re-asserted Present1 over %p (%s)", old, module_of(old));
    }
}

static HRESULT STDMETHODCALLTYPE run_nr(IDXGISwapChain *self) {
    if (g_disabled) return E_FAIL;
    { static int once; if (!once) { once = 1; phase_trace_from_env(); } }
    {
        static int checked;
        if (!checked) {
            checked = 1;
            const char *overlay = overlay_present();
            /* NR_NO_OVERLAY=1 refuses outright; NR_OVERLAY=1 runs anyway. An overlay that draws
             * into the backbuffer (RTSS's OSD) still wedges this frame path at the readback after
             * one frame -- measured 2026-10-30 with RTSS hooking for real (LOG 95), no exception
             * and no fence timeout, process alive: its OSD renders on a queue of its own and the
             * two queues then share the backbuffer. So the default steps aside instead of taking
             * the game down with it. An fps counter is not worth a frozen game. */
            const char *refuse = getenv("NR_NO_OVERLAY");
            const char *allow = getenv("NR_OVERLAY");
            if (refuse && atoi(refuse) != 0) {
                logf_("NR_NO_OVERLAY=1: DLSS-NR stays off for this process");
                g_disabled = 1;
                return E_FAIL;
            }
            /* Only a slot someone else owns means the overlay is actually drawing this swapchain:
             * RTSS loads its DLL into every process it injects into, and with the OSD (or just the
             * frame limiter) off it never touches the vtable -- that must not turn NR off. */
            /* Module-based, not slot-based: RTSS hooks Present with an inline patch on this
             * machine, so the vtable slot still reads as ours while its OSD draws -- and with the
             * OSD drawing, the frame path wedges at the readback Map (measured 2026-10-30). A
             * merely-loaded overlay therefore also stops NR here; NR_OVERLAY=1 overrides. */
            if (overlay) {
                /* Warn, do not refuse: RTSS's loader injects its DLL into every process whether or
                 * not its OSD is on, so "module loaded" cannot mean "NR must stay off" -- that
                 * disables NR for anyone merely running RTSS (it did, on the gate's d3dtest too).
                 * NR_NO_OVERLAY=1 refuses; otherwise NR runs and the log says what an OSD costs. */
                (void)allow;
                { const char *hb = getenv("NR_HOOK_BYTES");
                  if (hb && atoi(hb) != 0 && g_presents < 6) log_hook_bytes("hookbytes@first"); }
                logf_("overlay %s is loaded (RTSS's loader injects it into every process)", overlay);
                logf_("  running; if RTSS's OSD is ON for this game the frame path wedges one frame"
                      " in (LOG 95): turn the OSD off, or set NR_NO_OVERLAY=1");
                g_overlay_trace = (g_presents < 60);
                reassert_present_hook(self);
            }
        }
    }
    { const char *nc = getenv("NR_NOCOPY"); if (nc && atoi(nc) != 0) return E_FAIL; }
    if (g_skip_frames > 0) { g_skip_frames--; return E_FAIL; }
    /* the previous frame's copy-back is still in flight: wait here instead of at the end of
     * that frame, so Present is not held up by a fence that only the next frame needs */
    if (g_fence_pending) { wait_fence(); g_fence_pending = 0; }
    /* the previous frame's copy-back is complete, so the session can be torn down safely */
    if (g_switch_req) { g_switch_req = 0; do_switch(g_want); g_want[0] = 0; }
    /* F9 stays here, after the switch: with NR off this is the only point that still runs, so
     * F8 has to be handled above it or pressing F8 while off would do nothing. */
    if (g_nr_off) return E_FAIL;
    /* No bail on a missing live session here: ResizeBuffers closes it and leaves g_restart_live
     * set, and the reopen lives further down (after init_once). Returning early would skip that
     * reopen and wedge NR off for the rest of the process -- it did, on this game, which calls
     * ResizeBuffers on its title screen. The check after the reopen covers a failed switch too. */
    if (!g_queue || !g_dev) return E_FAIL;
    if (g_fmt != DXGI_FORMAT_UNKNOWN && (g_fmt != DXGI_FORMAT_B8G8R8A8_UNORM &&
        g_fmt != DXGI_FORMAT_R8G8B8A8_UNORM && g_fmt != DXGI_FORMAT_R10G10B10A2_UNORM)) return E_FAIL;

    ID3D12Resource *bb = NULL;
    UINT idx = 0;
    if (g_swap) idx = g_swap->lpVtbl->GetCurrentBackBufferIndex(g_swap);
    if (FAILED(self->lpVtbl->GetBuffer(self, idx, &IID_ID3D12Resource, (void **)&bb)) || !bb) return E_FAIL;
    D3D12_RESOURCE_DESC bd; memset(&bd, 0, sizeof(bd)); bb->lpVtbl->GetDesc(bb, &bd);
    UINT w = (UINT)bd.Width, h = bd.Height;

    if (!g_ready || w != g_w || h != g_h) {
        g_ready = 0;
        if (!init_once(bb, w, h, bd.Format)) { bb->lpVtbl->Release(bb); return E_FAIL; }
    }
    if (!g_live && g_restart_live && g_nr) {
        g_live = nr_frame_live_open(g_nr);
        g_restart_live = 0;
        logf_("NR session restarted at %ux%u: %s", w, h, g_live ? "ok" : nr_frame_error());
    }
    if (!g_live) { bb->lpVtbl->Release(bb); return E_FAIL; }

    size_t npix = (size_t)w * h;
    int write_only = 0;

    g_stage = 1;   /* readback copy + decode */
    double t_rb0 = now_ms();
    // 1. copy the backbuffer into the readback buffer (NR_ASYNC: this frame's copy is queued
    // and the network reads the previous frame's, already complete)
    ID3D12Resource *rb_write = g_readback, *rb_read = g_readback;
    if (g_async && g_readback_b) {
        rb_write = g_rb_slot ? g_readback_b : g_readback;
        rb_read  = g_rb_slot ? g_readback : g_readback_b;
    }
    set_stage(11);
    g_alloc->lpVtbl->Reset(g_alloc);
    set_stage(12);
    g_list->lpVtbl->Reset(g_list, g_alloc, NULL);
    set_stage(13);
    barrier(bb, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION dst = { 0 }, src = { 0 };
    dst.pResource = rb_write; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Footprint.Format = bd.Format;
    dst.PlacedFootprint.Footprint.Width = w;
    dst.PlacedFootprint.Footprint.Height = h;
    dst.PlacedFootprint.Footprint.Depth = 1;
    dst.PlacedFootprint.Footprint.RowPitch = w * 4;
    src.pResource = bb; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    g_list->lpVtbl->CopyTextureRegion(g_list, &dst, 0, 0, 0, &src, NULL);
    barrier(bb, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    g_list->lpVtbl->Close(g_list);
    set_stage(14);
    queue_submit(1, (ID3D12CommandList *const *)&g_list);
    set_stage(15);
    if (!g_async || !g_readback_b || !g_rb_ready) {   // first frame (or async off): wait for it
        wait_fence();
        rb_read = rb_write;
    }
    set_stage(16);

    // 2. read the frame into g_input
    D3D12_RANGE rr = { 0, (SIZE_T)w * h * 4 };
    unsigned char *map = NULL;
    (void)rb_write;
    set_stage(17);
    rb_read->lpVtbl->Map(rb_read, 0, &rr, (void **)&map);
    set_stage(18);
    if (!map) { bb->lpVtbl->Release(bb); return E_FAIL; }
    if (g_overlay_trace) logf_("map ok, first texel %08x", *(const unsigned int *)map);
    set_stage(22);
    if (bd.Format == DXGI_FORMAT_B8G8R8A8_UNORM) {
        memcpy(g_input, map, npix * 4);
    } else if (bd.Format == DXGI_FORMAT_R10G10B10A2_UNORM) {
        enc_decode_r10((const unsigned int *)map, g_input, npix, g_simd);
    } else {
        for (size_t i = 0; i < npix; i++) {
            g_input[i*4+0] = map[i*4+2]; g_input[i*4+1] = map[i*4+1];
            g_input[i*4+2] = map[i*4+0]; g_input[i*4+3] = 255;
        }
    }
    D3D12_RANGE wr = { 0, 0 };
    set_stage(19);
    rb_read->lpVtbl->Unmap(rb_read, 0, &wr);
    set_stage(20);
    g_t_rb_last = now_ms() - t_rb0;
    g_t_rb += g_t_rb_last;

    set_stage(3);   /* the network */
    // 3. run the network, carry the last residual, or reuse the last picture when the
    // frame barely changed (menus, paused games, static HUD): no network at all then.
    g_frame_index++;
    size_t still = 0;
    if (g_ui_mask && g_prev_valid) {
        for (size_t i = 0; i < npix; i++) {
            int d0 = (int)g_input[i*4+0] - (int)g_prev[i*4+0];
            int d1 = (int)g_input[i*4+1] - (int)g_prev[i*4+1];
            int d2 = (int)g_input[i*4+2] - (int)g_prev[i*4+2];
            if (d0 < 0) d0 = -d0; if (d1 < 0) d1 = -d1; if (d2 < 0) d2 = -d2;
            int d = d0 > d1 ? d0 : d1; if (d2 > d) d = d2;
            if (d <= g_ui_thresh) still++;
        }
    }
    set_stage(21);
    /* the picture moving keeps the network running for g_ui_hold more frames, so a menu
     * that animates is paced evenly instead of alternating 4 ms and 25 ms frames */
    int still_frame = (g_ui_mask && g_prev_valid && still * 100 > npix * 95);
    if (g_ui_mask && g_prev_valid && !still_frame) g_last_change = g_frame_index;
    if (still_frame && (g_frame_index - g_last_change) > (unsigned)g_ui_hold) {
        /* Hand back the last output for the pixels that did not move, but take the ones that
         * did from this frame. Handing back the whole output -- which is what this did -- threw
         * away every change in the up-to-5% "still" remainder, and a game's UI is exactly that
         * size: a hover, a click animation, a blinking prompt would freeze while the rest of the
         * screen was reused (LOG 103). The network still does not run, which is the point. */
        size_t patched = 0;
        for (size_t i = 0; i < npix; i++) {
            int d0 = (int)g_input[i*4+0] - (int)g_prev[i*4+0];
            int d1 = (int)g_input[i*4+1] - (int)g_prev[i*4+1];
            int d2 = (int)g_input[i*4+2] - (int)g_prev[i*4+2];
            if (d0 < 0) d0 = -d0; if (d1 < 0) d1 = -d1; if (d2 < 0) d2 = -d2;
            int d = d0 > d1 ? d0 : d1; if (d2 > d) d = d2;
            if (d > g_ui_thresh) {
                g_output[i*4+0] = g_input[i*4+0];
                g_output[i*4+1] = g_input[i*4+1];
                g_output[i*4+2] = g_input[i*4+2];
                patched++;
            }
        }
        g_ui_patched += patched;
        memcpy(g_prev, g_input, npix * 4);
        g_nr_skipped++;
        goto upload;
    }
    int every = g_adapt ? g_every_now : g_every_floor;
    int run = (every <= 1) || ((g_frame_index % (UINT)every) == 1) || !g_prev_valid;
    if (run) {
        memcpy(g_output, g_input, npix * 4);
        int dump = (g_frames == 900);
        if (dump) dump_temp("nr-game_in.bmp", g_input, w, h);
        double t0 = now_ms();
        if (g_trace_frames < 3) logf_("stage %d: nr call %dx%d scale=%.2f", g_trace_frames, w, h,
                                      g_settings.render_scale);
        int rc = nr_frame_live_run(g_live, &g_params, &g_settings, g_output, (int)w, (int)h, 1,
                                   g_output, NULL);
        g_nr_ms += now_ms() - t0;
        if (g_trace_frames < 3) logf_("stage %d: nr done rc=%d in %.1f ms", g_trace_frames, rc,
                                      now_ms() - t0);
        g_nr_runs++;
        if (dump) dump_temp("nr-game_out.bmp", g_output, w, h);
        if (rc != 0 && (g_frames < 3)) logf_("nr run rc=%d: %s", rc, nr_frame_error());
        if (g_residual) {
            for (size_t i = 0; i < npix; i++)
                for (int c = 0; c < 3; c++) {
                    int d = (int)g_output[i*4+c] - (int)g_input[i*4+c];
                    g_residual[i*3+c] = (short)(d < -32768 ? -32768 : d > 32767 ? 32767 : d);
                }
        }
        // UI mix (NR_UI_MIX=1 only): pixels the game did not change keep the game's own
        // value. It was on by default until a moving character's skin flickered: the skin's
        // per-pixel delta sits near the threshold, so pixels flip between raw and NR'd every
        // frame. The whole-frame skip above is what actually pays; this stays opt-in.
        if (g_ui_mask && g_ui_mix && g_prev_valid) {
            if (still * 100 < npix * 55) {
                for (size_t i = 0; i < npix; i++) {
                    int d0 = (int)g_input[i*4+0] - (int)g_prev[i*4+0];
                    int d1 = (int)g_input[i*4+1] - (int)g_prev[i*4+1];
                    int d2 = (int)g_input[i*4+2] - (int)g_prev[i*4+2];
                    if (d0 < 0) d0 = -d0; if (d1 < 0) d1 = -d1; if (d2 < 0) d2 = -d2;
                    int d = d0 > d1 ? d0 : d1; if (d2 > d) d = d2;
                    if (d <= g_ui_thresh) {
                        g_output[i*4+0] = g_input[i*4+0];
                        g_output[i*4+1] = g_input[i*4+1];
                        g_output[i*4+2] = g_input[i*4+2];
                    }
                }
            }
        }
        g_prev_valid = 1;
    } else if (g_residual) {
        for (size_t i = 0; i < npix; i++) {
            for (int c = 0; c < 3; c++) {
                int v = (int)g_input[i*4+c] + g_residual[i*3+c];
                g_output[i*4+c] = (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v);
            }
            g_output[i*4+3] = 255;
        }
    } else {
        memcpy(g_output, g_input, npix * 4);
    }
    double t_cp0 = now_ms();
    /* g_prev only feeds the static-frame test; without the mask it is dead traffic */
    if (g_ui_mask) memcpy(g_prev, g_input, npix * 4);
    g_t_cp += now_ms() - t_cp0;

upload:
    set_stage(4);   /* encode + upload + copy back */
    // 3. upload and copy back
    double t_enc0 = now_ms();
    if (g_upload_map) {
        if (bd.Format == DXGI_FORMAT_R10G10B10A2_UNORM) {
            enc_encode_r10(g_output, (unsigned int *)g_upload_map, (size_t)w * h, g_simd);
        } else if (bd.Format == DXGI_FORMAT_R8G8B8A8_UNORM) {
            for (size_t i = 0; i < (size_t)w * h; i++) {
                g_upload_map[i*4+0] = g_output[i*4+2]; g_upload_map[i*4+1] = g_output[i*4+1];
                g_upload_map[i*4+2] = g_output[i*4+0]; g_upload_map[i*4+3] = 255;
            }
        } else {
            memcpy(g_upload_map, g_output, (size_t)w * h * 4);
        }
    }
    g_alloc->lpVtbl->Reset(g_alloc);
    g_list->lpVtbl->Reset(g_list, g_alloc, NULL);
    D3D12_TEXTURE_COPY_LOCATION s2 = { 0 }, d2 = { 0 };
    s2.pResource = g_upload; s2.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    s2.PlacedFootprint.Footprint.Format = bd.Format;
    s2.PlacedFootprint.Footprint.Width = w;
    s2.PlacedFootprint.Footprint.Height = h;
    s2.PlacedFootprint.Footprint.Depth = 1;
    s2.PlacedFootprint.Footprint.RowPitch = w * 4;
    d2.pResource = bb; d2.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    g_list->lpVtbl->CopyTextureRegion(g_list, &d2, 0, 0, 0, &s2, NULL);
    barrier(bb, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
    g_list->lpVtbl->Close(g_list);
    queue_submit(1, (ID3D12CommandList *const *)&g_list);
    set_stage(5);   /* submitting the copy-back */
    g_fence_pending = 1;                // waited for at the top of the next frame
    g_t_enc += now_ms() - t_enc0;
    if (g_async && g_readback_b) { g_rb_slot ^= 1; g_rb_ready = 1; }
    g_t_rest += now_ms() - t_rb0 - g_t_rb_last;   // everything after the readback
    g_t_frames++;
    bb->lpVtbl->Release(bb);
    if (g_trace_frames < 3) { logf_("stage %d: upload done", g_trace_frames); g_trace_frames++; }
    if ((++g_frames % 60) == 0) {
        /* t_ms: the hook's own clock, so a reader turns two frame counts into a rate
         * without guessing the window -- at 15 fps one line covers four seconds */
        logf_("frames=%d %ux%u nr_ms=%.2f runs=%d skipped=%d ui_px=%zu every=%d rb_ms=%.2f rest_ms=%.2f"
              " async=%d cp_ms=%.2f enc_ms=%.2f t_ms=%llu", g_frames, w, h,
              g_nr_runs ? g_nr_ms / g_nr_runs : 0.0, g_nr_runs, g_nr_skipped, g_ui_patched, g_every_now,
              g_t_frames ? g_t_rb / g_t_frames : 0.0, g_t_frames ? g_t_rest / g_t_frames : 0.0,
              g_async,
              g_t_frames ? g_t_cp / g_t_frames : 0.0, g_t_frames ? g_t_enc / g_t_frames : 0.0,
              (unsigned long long)(GetTickCount64() - g_start_ms));
        g_t_rb = 0; g_t_rest = 0; g_t_cp = 0; g_t_enc = 0; g_t_frames = 0;
        /* all 60 frames static: say why the network did nothing, once in a while */
        if (!g_nr_runs && g_nr_skipped == 60 && (g_frames % 600) == 0)
            logf_("  NR idle: the network never ran (ui_mask=%d, the frame barely changed); the"
                  " pixels that did move were taken from the frame itself, so a UI still updates."
                  " Move in the game, or set NR_UI_MASK=0 to force the network", g_ui_mask);
        if (g_prof) { char pb[640]; if (nr_frame_profile_text(pb, sizeof pb)) logf_("%s", pb); }
        /* adaptive: measured frame rate over the last second. Under ~45 fps the network is
         * what is holding the game back, so run it less often; back to the floor once the
         * frame rate has room again (menus are the case that benefits) */
        if (g_adapt) {
            ULONGLONG now = GetTickCount64();
            if (!g_window_start) { g_window_start = now; g_window_frames = g_frames; }
            else if (now - g_window_start >= 1000) {
                double fps = (g_frames - g_window_frames) * 1000.0 / (double)(now - g_window_start);
                if (fps < 45.0 && g_every_now < 3) {
                    g_every_now++;
                    logf_("adaptive: %.1f fps -> every=%d", fps, g_every_now);
                } else if (fps > 75.0 && g_every_now > g_every_floor) {
                    g_every_now--;
                    logf_("adaptive: %.1f fps -> every=%d", fps, g_every_now);
                }
                g_window_start = now;
                g_window_frames = g_frames;
            }
        }
        g_nr_ms = 0.0;
        g_nr_runs = 0;
        g_nr_skipped = 0;
        g_ui_patched = 0;
    }
    return S_OK;
}

/* A fault inside the frame path must never take the game down with it: log it, stop touching
 * the swapchain, and let the game present its own frame from then on. */
/* Where in the frame path a fault happened (state: g_stage). Without it an overlay that breaks
 * one phase is reported as "an exception", and the phase is what says which call it broke. */
static int on_frame_fault(unsigned code, EXCEPTION_POINTERS *ep) {
    const void *at = NULL, *access = NULL;
    if (ep && ep->ExceptionRecord) {
        at = ep->ExceptionRecord->ExceptionAddress;
        if (ep->ExceptionRecord->NumberParameters > 1)
            access = (const void *)ep->ExceptionRecord->ExceptionInformation[1];
    }
    logf_("!! exception 0x%08X at %p accessing %p, stage=%d: NR disabled for this process",
          code, at, access, g_stage);
    g_disabled = 1;
    return EXCEPTION_EXECUTE_HANDLER;
}



/* Called with g_in_present already 1 means an overlay chained back into this hook. Present the
 * frame through DXGI and say so once, instead of recursing. */
static HRESULT present_reentered(const char *which, void *self, UINT sync, UINT flags) {
    if (InterlockedIncrement(&g_present_cycles) <= 3)
        logf_("%s re-entered: an overlay chains back into this hook -- presenting through DXGI"
              " directly instead of recursing", which);
    if (g_real_Present)
        return ((HRESULT (STDMETHODCALLTYPE *)(void *, UINT, UINT))g_real_Present)(self, sync, flags);
    logf_("  no DXGI Present to fall back on: this frame is dropped");
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE my_Present(IDXGISwapChain *self, UINT sync, UINT flags) {
    if (g_in_present > 0) return present_reentered("present", self, sync, flags);
    g_in_present++;
    poll_hotkeys();
    /* the first few presents are logged whatever the network does, so a game that stalls or
     * dies right after startup leaves a trail instead of just stopping */
    if (++g_presents <= 5)
        logf_("present %u t_ms=%llu", g_presents,
              (unsigned long long)(GetTickCount64() - g_start_ms));
    if (!g_vt_reported) {
        void **vt = *(void ***)self;
        if (vt && vt[8] != (void *)my_Present) {
            logf_("vtable[8] is %p (%s), not our hook: another overlay patched over it",
                  vt[8], module_of(vt[8]));
            g_vt_reported = 1;
        }
    }
    {   /* NR_TRACE=1: one line a frame, what the frame path decided. It is what tells "NR is off"
         * apart from "our Present is not in the chain any more" when an overlay is involved. */
        const char *tr = getenv("NR_TRACE");
        if (tr && atoi(tr) != 0)
            logf_("trace present %u: disabled=%d nroff=%d live=%d queue=%p txt=%d pending=%d",
                  g_presents, g_disabled, g_nr_off, g_live ? 1 : 0, (void *)g_queue, g_ready, g_fence_pending);
    }
    if (!g_disabled) {
        __try { run_nr(self); }
        __except (on_frame_fault(GetExceptionCode(), GetExceptionInformation())) { }
    }
    /* with an overlay in the chain the tail call is somebody else's code too, so it gets the same
     * treatment -- a fault there used to take the whole game down with no log line at all */
    { static int tail_logged; if (g_vt_reported && tail_logged < 40) { tail_logged++; logf_("frame path done, stage=%d", g_stage); } }
    /* NR_TEST_REENTRY=1 (test knob, off by default): call this hook the way an overlay that
     * saved it as its own "original" would, once per process, to prove the guard cannot recurse. */
    /* g_vt_reported is set when an overlay owns the slot; the tail then runs its code */
    {
        static int done;
        const char *tr = getenv("NR_TEST_REENTRY");
        if (tr && atoi(tr) != 0 && !done && g_live) { done = 1; my_Present(self, sync, flags); }
    }
    HRESULT hr = ((HRESULT (STDMETHODCALLTYPE *)(IDXGISwapChain *, UINT, UINT))orig_Present)(self, sync, flags);
    g_in_present--;
    return hr;
}

static HRESULT STDMETHODCALLTYPE my_Present1(IDXGISwapChain1 *self, UINT sync, UINT flags,
                                             const DXGI_PRESENT_PARAMETERS *p) {
    if (g_in_present > 0) return present_reentered("present1", self, sync, flags);
    g_in_present++;
    poll_hotkeys();
    if (++g_presents <= 5)
        logf_("present1 %u t_ms=%llu", g_presents,
              (unsigned long long)(GetTickCount64() - g_start_ms));
    if (!g_disabled) {
        __try { run_nr((IDXGISwapChain *)self); }
        __except (on_frame_fault(GetExceptionCode(), GetExceptionInformation())) { }
    }
    HRESULT hr = ((HRESULT (STDMETHODCALLTYPE *)(IDXGISwapChain1 *, UINT, UINT, const DXGI_PRESENT_PARAMETERS *))
            orig_Present1)(self, sync, flags, p);
    g_in_present--;
    return hr;
}

static void STDMETHODCALLTYPE my_ExecuteCommandLists(ID3D12CommandQueue *self, UINT n, ID3D12CommandList *const *l) {
    if (!g_queue) { g_queue = self; logf_("queue recorded %p", (void *)self); }
    ((void (STDMETHODCALLTYPE *)(ID3D12CommandQueue *, UINT, ID3D12CommandList *const *))
     orig_ExecuteCommandLists)(self, n, l);
}

static HRESULT STDMETHODCALLTYPE my_CreateCommandQueue(ID3D12Device *self, const D3D12_COMMAND_QUEUE_DESC *desc,
                                                       REFIID riid, void **ppv) {
    logf_("CreateCommandQueue called type=%d from %s", desc ? (int)desc->Type : -1, module_of(_ReturnAddress()));
    HRESULT hr = ((HRESULT (STDMETHODCALLTYPE *)(ID3D12Device *, const D3D12_COMMAND_QUEUE_DESC *, REFIID, void **))
                  orig_CreateCommandQueue)(self, desc, riid, ppv);
    if (SUCCEEDED(hr) && ppv && *ppv && desc->Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
        /* Adopt every direct queue, the way this always did: the game's own queues are created in
         * sequence and the last one is the one the frame is presented from. "Keep the first" was
         * measured on 2026-10-30 to wedge the very first NR frame of the game at the readback Map
         * (the copy went out on a queue the presentation did not use), so it is not the fix for an
         * overlay's queue arriving later -- that one is flagged and logged instead. */
        if (g_queue) {
            g_queue_foreign++;
            logf_("direct queue %p replaces %p (queue #%d)", *ppv, (void *)g_queue, g_queue_foreign + 1);
        }
        {
            g_dev = self; g_queue = (ID3D12CommandQueue *)*ppv;
            void *old = NULL;
            patch_vtable(*ppv, 10, (void *)my_ExecuteCommandLists, &old);
            if (old) orig_ExecuteCommandLists = old;
            g_ecl = (PFN_ECL)old;
            if (!g_ecl) g_ecl = (PFN_ECL)(*(void ***)*ppv)[10];
            g_sig = (PFN_SIG)g_queue->lpVtbl->Signal;
            logf_("direct queue %p (device %p)", *ppv, (void *)self);
            /* the game's device is alive now: build ours beside it, off the Present path */
            start_warm_open();
        }
    }
    return hr;
}

static void patch_swapchain(IDXGISwapChain *sc);
static void *orig_CreateSwapChainForComposition;

static HRESULT STDMETHODCALLTYPE my_CreateSwapChainForComposition(IDXGIFactory2 *self, IUnknown *dev,
        const DXGI_SWAP_CHAIN_DESC1 *d, IDXGIOutput *o, IDXGISwapChain1 **out) {
    logf_("CreateSwapChainForComposition called %ux%u fmt=%d", d ? d->Width : 0, d ? d->Height : 0, d ? (int)d->Format : 0);
    HRESULT hr = ((HRESULT (STDMETHODCALLTYPE *)(IDXGIFactory2 *, IUnknown *, const DXGI_SWAP_CHAIN_DESC1 *,
                  IDXGIOutput *, IDXGISwapChain1 **))orig_CreateSwapChainForComposition)(self, dev, d, o, out);
    if (SUCCEEDED(hr) && out && *out) patch_swapchain((IDXGISwapChain *)*out);
    return hr;
}

static void *orig_ResizeBuffers;
static HRESULT STDMETHODCALLTYPE my_ResizeBuffers(IDXGISwapChain *self, UINT count, UINT w, UINT h,
                                                  DXGI_FORMAT fmt, UINT flags) {
    logf_("ResizeBuffers %ux%u fmt=%d", w, h, (int)fmt);
    if (g_fence && g_queue) wait_fence();
    g_fence_pending = 0;   /* the wait above is the waiting this frame needed */
    // drop the executed list's references to the old backbuffers before DXGI resizes
    if (g_list && g_alloc) {
        g_alloc->lpVtbl->Reset(g_alloc);
        g_list->lpVtbl->Reset(g_list, g_alloc, NULL);
    }
    g_skip_frames = 2;
    if (g_live) { nr_frame_live_close(g_live); g_live = NULL; }   // restart the session, not the weights
    g_restart_live = 1;
    release_buffers();   // the swapchain cannot resize while our buffers hold references
    HRESULT hr = ((HRESULT (STDMETHODCALLTYPE *)(IDXGISwapChain *, UINT, UINT, UINT, DXGI_FORMAT, UINT))
                  orig_ResizeBuffers)(self, count, w, h, fmt, flags);
    logf_("ResizeBuffers hr=0x%08lx", (unsigned long)hr);
    if (FAILED(hr)) {
        logf_("resize failed: NR disabled for this process");
        g_disabled = 1;
        release_buffers();
    }
    return hr;
}

static void patch_swapchain(IDXGISwapChain *sc) {
    void *old = NULL;
    patch_vtable(sc, 8, (void *)my_Present, &old);
    if (old && old != (void *)my_Present) {
        orig_Present = old;
        /* DXGI's own Present, kept before a late overlay can wrap it: the fallback when one
         * chains straight back into this hook (see present_reentered) */
        const char *m = module_of(old);
        if (!g_real_Present && m && !_stricmp(m, "dxgi.dll")) g_real_Present = old;
    }
    patch_vtable(sc, 22, (void *)my_Present1, &old);
    if (old && old != (void *)my_Present1) {
        orig_Present1 = old;
        const char *m = module_of(old);
        if (!g_real_Present1 && m && !_stricmp(m, "dxgi.dll")) g_real_Present1 = old;
    }
    {
        const char *rh = getenv("NR_RESIZE_HOOK");
        if (!rh || atoi(rh) != 0) {
            patch_vtable(sc, 13, (void *)my_ResizeBuffers, &old);
            if (old && old != (void *)my_ResizeBuffers) orig_ResizeBuffers = old;
        }
    }
    if (!g_swap) sc->lpVtbl->QueryInterface(sc, &IID_IDXGISwapChain3, (void **)&g_swap);
    /* who owned Present before us: an overlay (RTSS, Steam, Discord) hooked in the same slot
     * is the first thing to rule out when a game dies right after NR opens */
    logf_("swapchain patched %p Present=%p (%s) Present1=%p (%s)", (void *)sc,
          orig_Present, module_of(orig_Present), orig_Present1, module_of(orig_Present1));
}

static HRESULT STDMETHODCALLTYPE my_CreateSwapChainForHwnd(IDXGIFactory2 *self, IUnknown *dev, HWND hwnd,
        const DXGI_SWAP_CHAIN_DESC1 *d, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fd, IDXGIOutput *o,
        IDXGISwapChain1 **out) {
    logf_("CreateSwapChainForHwnd called %ux%u fmt=%d", d ? d->Width : 0, d ? d->Height : 0, d ? (int)d->Format : 0);
    HRESULT hr = ((HRESULT (STDMETHODCALLTYPE *)(IDXGIFactory2 *, IUnknown *, HWND, const DXGI_SWAP_CHAIN_DESC1 *,
                  const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *, IDXGIOutput *, IDXGISwapChain1 **))
                  orig_CreateSwapChainForHwnd)(self, dev, hwnd, d, fd, o, out);
    if (SUCCEEDED(hr) && out && *out) patch_swapchain((IDXGISwapChain *)*out);
    return hr;
}

static void *orig_CreateSwapChain;
static HRESULT STDMETHODCALLTYPE my_CreateSwapChain(IDXGIFactory *self, IUnknown *dev, DXGI_SWAP_CHAIN_DESC *d,
                                                    IDXGISwapChain **out) {
    if (!orig_CreateSwapChain) orig_CreateSwapChain = get_orig(self, 10);
    HRESULT hr = ((HRESULT (STDMETHODCALLTYPE *)(IDXGIFactory *, IUnknown *, DXGI_SWAP_CHAIN_DESC *, IDXGISwapChain **))
                  orig_CreateSwapChain)(self, dev, d, out);
    if (SUCCEEDED(hr) && out && *out) patch_swapchain(*out);
    return hr;
}

static void patch_factory(IDXGIFactory *f) {
    void *old = NULL;
    patch_vtable(f, 10, (void *)my_CreateSwapChain, &old);
    if (old) orig_CreateSwapChain = old;
    patch_vtable(f, 15, (void *)my_CreateSwapChainForHwnd, &old);
    if (old) orig_CreateSwapChainForHwnd = old;
    patch_vtable(f, 24, (void *)my_CreateSwapChainForComposition, &old);
    if (old) orig_CreateSwapChainForComposition = old;
    logf_("factory patched %p", (void *)f);
}

static HRESULT WINAPI my_CreateDXGIFactory2(UINT flags, REFIID riid, void **out) {
    enter_export(&g_x_f2);
    HRESULT hr = real_CreateDXGIFactory2(flags, riid, out);
    leave_export(&g_x_f2, (void *)my_CreateDXGIFactory2);
    if (SUCCEEDED(hr) && out && *out) patch_factory((IDXGIFactory *)*out);
    return hr;
}
static HRESULT WINAPI my_CreateDXGIFactory1(REFIID riid, void **out) {
    enter_export(&g_x_f1);
    HRESULT hr = real_CreateDXGIFactory1(riid, out);
    leave_export(&g_x_f1, (void *)my_CreateDXGIFactory1);
    if (SUCCEEDED(hr) && out && *out) patch_factory((IDXGIFactory *)*out);
    return hr;
}
static HRESULT WINAPI my_CreateDXGIFactory(REFIID riid, void **out) {
    enter_export(&g_x_f0);
    HRESULT hr = real_CreateDXGIFactory(riid, out);
    leave_export(&g_x_f0, (void *)my_CreateDXGIFactory);
    if (SUCCEEDED(hr) && out && *out) patch_factory((IDXGIFactory *)*out);
    return hr;
}
static HRESULT WINAPI my_D3D12CreateDevice(IUnknown *adapter, D3D_FEATURE_LEVEL fl, REFIID riid, void **out) {
    /* who is asking: the game, or an overlay building its OSD renderer through this export. An
     * overlay with its own device and queue drawing into the presented backbuffer is the shape
     * the frame path has to serialize against, so the caller module is the fact that matters. */
    logf_("D3D12CreateDevice called fl=0x%x from %s", (unsigned)fl, module_of(_ReturnAddress()));
    enter_export(&g_x_d3d12);
    HRESULT hr = real_D3D12CreateDevice(adapter, fl, riid, out);
    leave_export(&g_x_d3d12, (void *)my_D3D12CreateDevice);
    if (SUCCEEDED(hr) && out && *out) {
        void *old = NULL;
        patch_vtable(*out, 8, (void *)my_CreateCommandQueue, &old);
        if (old) orig_CreateCommandQueue = old;
        g_dev = (ID3D12Device *)*out;
        logf_("device patched %p vtable[8]=%p my=%p", *out, (*(void ***)*out)[8], (void *)my_CreateCommandQueue);
    }
    return hr;
}


// ---------------- IAT patching ----------------
static HMODULE g_seen[512];
static int g_seen_count;
static int seen_once(HMODULE m) {
    for (int i = 0; i < g_seen_count; i++) if (g_seen[i] == m) return 0;
    if (g_seen_count < 512) g_seen[g_seen_count++] = m;
    return 1;
}

static const char *export_name(HMODULE mod, DWORD ord) {
    if (!mod) return NULL;
    BYTE *base = (BYTE *)mod;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    IMAGE_DATA_DIRECTORY *dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir->Size) return NULL;
    IMAGE_EXPORT_DIRECTORY *exp = (IMAGE_EXPORT_DIRECTORY *)(base + dir->VirtualAddress);
    DWORD *names = (DWORD *)(base + exp->AddressOfNames);
    WORD *ords = (WORD *)(base + exp->AddressOfNameOrdinals);
    for (DWORD i = 0; i < exp->NumberOfNames; i++)
        if ((DWORD)ords[i] + exp->Base == ord) return (const char *)(base + names[i]);
    return NULL;
}

static void patch_iat(HMODULE mod) {
    if (!mod || !seen_once(mod)) return;
    BYTE *base = (BYTE *)mod;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    IMAGE_DATA_DIRECTORY *dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir->Size) return;
    IMAGE_IMPORT_DESCRIPTOR *imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir->VirtualAddress);
    for (; imp->Name; imp++) {
        const char *dll = (const char *)(base + imp->Name);
        if (_stricmp(dll, "dxgi.dll") && _stricmp(dll, "d3d12.dll")) continue;
        IMAGE_THUNK_DATA *thunk = (IMAGE_THUNK_DATA *)(base + imp->OriginalFirstThunk);
        IMAGE_THUNK_DATA *iat = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
        for (; thunk->u1.Function; thunk++, iat++) {
            const char *import_name = NULL;
            if (thunk->u1.Ordinal & IMAGE_ORDINAL_FLAG) {
                DWORD ord = (DWORD)(thunk->u1.Ordinal & 0xFFFF);
                HMODULE target = GetModuleHandleA(dll);
                import_name = export_name(target, ord);
                if (!import_name) continue;
            } else {
                IMAGE_IMPORT_BY_NAME *nm = (IMAGE_IMPORT_BY_NAME *)(base + thunk->u1.AddressOfData);
                import_name = (const char *)nm->Name;
            }
            {
            const char *nm_name = import_name;
            void *repl = NULL;
            if (!_stricmp(dll, "dxgi.dll")) {
                if (!strcmp(nm_name, "CreateDXGIFactory2")) repl = (void *)my_CreateDXGIFactory2;
                else if (!strcmp(nm_name, "CreateDXGIFactory1")) repl = (void *)my_CreateDXGIFactory1;
                else if (!strcmp(nm_name, "CreateDXGIFactory")) repl = (void *)my_CreateDXGIFactory;
                if (repl && !real_CreateDXGIFactory2) {
                    HMODULE real = GetModuleHandleA("dxgi.dll");
                    real_CreateDXGIFactory2 = (PFN_CreateDXGIFactory2)GetProcAddress(real, "CreateDXGIFactory2");
                    real_CreateDXGIFactory1 = (PFN_CreateDXGIFactory1)GetProcAddress(real, "CreateDXGIFactory1");
                    real_CreateDXGIFactory  = (PFN_CreateDXGIFactory)GetProcAddress(real, "CreateDXGIFactory");
                    logf_("real dxgi %p %p %p", (void *)real_CreateDXGIFactory2,
                          (void *)real_CreateDXGIFactory1, (void *)real_CreateDXGIFactory);
                }
            } else {
                if (!strcmp(nm_name, "D3D12CreateDevice")) repl = (void *)my_D3D12CreateDevice;
                if (repl && !real_D3D12CreateDevice) {
                    HMODULE real = GetModuleHandleA("d3d12.dll");
                    real_D3D12CreateDevice = (PFN_D3D12CreateDevice)GetProcAddress(real, "D3D12CreateDevice");
                    logf_("real d3d12 %p", (void *)real_D3D12CreateDevice);
                }
            }
            if (repl) {
                DWORD oldp;
                if (VirtualProtect(&iat->u1.Function, sizeof(void *), PAGE_READWRITE, &oldp)) {
                    iat->u1.Function = (ULONG_PTR)repl;
                    VirtualProtect(&iat->u1.Function, sizeof(void *), oldp, &oldp);
                    logf_("IAT %s!%s -> %p", dll, nm_name, repl);
                }
            }
            }
        }
    }
}

static void install_all(void) {
    HMODULE dx = GetModuleHandleA("dxgi.dll");
    HMODULE d3 = GetModuleHandleA("d3d12.dll");
    if (dx && !g_x_f2.target) {
        real_CreateDXGIFactory2 = (PFN_CreateDXGIFactory2)GetProcAddress(dx, "CreateDXGIFactory2");
        real_CreateDXGIFactory1 = (PFN_CreateDXGIFactory1)GetProcAddress(dx, "CreateDXGIFactory1");
        real_CreateDXGIFactory  = (PFN_CreateDXGIFactory)GetProcAddress(dx, "CreateDXGIFactory");
        install_export(&g_x_f2, dx, "CreateDXGIFactory2", (void *)my_CreateDXGIFactory2);
        install_export(&g_x_f1, dx, "CreateDXGIFactory1", (void *)my_CreateDXGIFactory1);
        install_export(&g_x_f0, dx, "CreateDXGIFactory",  (void *)my_CreateDXGIFactory);
    }
    if (d3 && !g_x_d3d12.target) {
        real_D3D12CreateDevice = (PFN_D3D12CreateDevice)GetProcAddress(d3, "D3D12CreateDevice");
        install_export(&g_x_d3d12, d3, "D3D12CreateDevice", (void *)my_D3D12CreateDevice);
    }
}

static DWORD WINAPI scan_thread(LPVOID param) {
    HMODULE self = (HMODULE)param;
    for (int iter = 0; iter < 1200; iter++) {   // ~5 minutes at 250 ms
        install_all();
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
        if (snap != INVALID_HANDLE_VALUE) {
            MODULEENTRY32W me = { sizeof(me) };
            if (Module32FirstW(snap, &me)) {
                do {
                    if ((HMODULE)me.modBaseAddr != self)
                        patch_iat((HMODULE)me.modBaseAddr);
                } while (Module32NextW(snap, &me));
            }
            CloseHandle(snap);
        }
        Sleep(250);
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        /* Before anything opens the library: NR_INPUT_VIEW has to be in the environment when
         * nr_frame_open reads its options, and the in-place input is 1.1 ms cheaper on the B580
         * (LOG 41). A user's own value always wins. */
        /* _putenv_s, not SetEnvironmentVariableA: the CRT's getenv reads its own copy of the
         * environment, which only the _putenv family updates. */
        if (!getenv("NR_INPUT_VIEW")) _putenv_s("NR_INPUT_VIEW", "1");
        g_start_ms = GetTickCount64();
        logf_("dll attached");
        InitializeCriticalSection(&g_cs); g_cs_ready = 1;
        install_all();
        patch_iat(GetModuleHandleA(NULL));
        logf_("IAT patch done");
        CreateThread(NULL, 0, scan_thread, (LPVOID)inst, 0, NULL);
    }
    return TRUE;
}