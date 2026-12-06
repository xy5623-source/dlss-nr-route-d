// overlay_sim.dll -- stands in for RTSS's OSD, so "an overlay hooks Present after this hook
// was installed" can be reproduced without touching RTSS, its profiles or an elevated process.
//
// d3dtest loads it at a chosen frame and calls sim_attach(swapchain). From then on the call
// order is  game -> overlay_sim -> NR hook -> DXGI  which is what an overlay that injects
// later (RTSS ships InjectionDelay=15000) produces. It copies the object's vtable and replaces
// Present/Present1, chaining to what was there -- the same move the NR hook makes.
//
// SIM_DRAW=1 also does what the OSD does: a GPU pass on its OWN direct queue that writes a block
// into the presented backbuffer, waited for before Present is forwarded.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#define SIM_SLOTS 96

static void *g_prev_present, *g_prev_present1;
static LONG  g_calls;
static int   g_draw = -1;               // -1: read the env on the first call
static char  g_log[MAX_PATH];

static ID3D12CommandQueue        *g_queue;
static ID3D12CommandAllocator    *g_alloc;
static ID3D12GraphicsCommandList *g_list;
static ID3D12Fence               *g_fence;
static UINT64                     g_fence_value;
static ID3D12Resource            *g_src;      // 64x64 RGBA upload buffer with the "OSD" block
static const UINT                 SRC_W = 64, SRC_H = 64;

static void slog(const char *fmt, ...) {
    if (!g_log[0]) {
        const char *p = getenv("SIM_LOG");
        snprintf(g_log, sizeof g_log, "%s", (p && p[0]) ? p : "F:\\DS_WorkS\\dlss-nr\\logs\\overlay_sim.log");
    }
    FILE *f = fopen(g_log, "a");
    if (!f) return;
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
    fputc('\n', f); fclose(f);
}

static ID3D12CommandQueue *g_game_queue;   // set by sim_attach2: draw on the game's queue instead
static int sim_init(ID3D12Device *dev) {
    if (g_queue) return 1;
    if (g_game_queue) {                  // what RTSS does: one pass on the queue the frame is already on
        g_queue = g_game_queue;
        slog("draw: using the game's queue %p", (void *)g_queue);
    } else {
        D3D12_COMMAND_QUEUE_DESC qd = { 0 };
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(dev->lpVtbl->CreateCommandQueue(dev, &qd, &IID_ID3D12CommandQueue, (void **)&g_queue))) { slog("draw: queue failed"); return 0; }
    }
    dev->lpVtbl->CreateCommandAllocator(dev, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&g_alloc);
    dev->lpVtbl->CreateCommandList(dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_alloc, NULL,
                                   &IID_ID3D12GraphicsCommandList, (void **)&g_list);
    g_list->lpVtbl->Close(g_list);
    dev->lpVtbl->CreateFence(dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&g_fence);
    /* the "OSD" itself: an upload-heap buffer, so the copy needs no descriptor heap */
    D3D12_RESOURCE_DESC rd = { 0 };
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = (UINT64)SRC_W * SRC_H * 4;
    rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_UNKNOWN; rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES hp = { D3D12_HEAP_TYPE_UPLOAD, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 1, 1 };
    if (FAILED(dev->lpVtbl->CreateCommittedResource(dev, &hp, D3D12_HEAP_FLAG_NONE, &rd,
            D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void **)&g_src))) {
        slog("draw: src buffer failed"); g_queue = NULL; return 0;
    }
    void *map = NULL;
    D3D12_RANGE none = { 0, 0 };
    if (SUCCEEDED(g_src->lpVtbl->Map(g_src, 0, &none, &map)) && map) {
        unsigned char *p = (unsigned char *)map;
        for (UINT y = 0; y < SRC_H; y++) for (UINT x = 0; x < SRC_W; x++) {
            unsigned char *o = p + (y * SRC_W + x) * 4;
            o[0] = (unsigned char)(x * 4); o[1] = (unsigned char)(y * 4); o[2] = 200; o[3] = 255;
        }
        g_src->lpVtbl->Unmap(g_src, 0, &none);
    }
    slog("draw: own queue %p on device %p", (void *)g_queue, (void *)dev);
    return 1;
}

/* what the OSD pass does: write into the backbuffer on a queue of its own, then wait for it */
static void sim_draw_osd(IDXGISwapChain *sc) {
    IDXGISwapChain3 *sc3 = NULL;
    if (FAILED(sc->lpVtbl->QueryInterface(sc, &IID_IDXGISwapChain3, (void **)&sc3)) || !sc3) return;
    UINT idx = sc3->lpVtbl->GetCurrentBackBufferIndex(sc3);
    ID3D12Resource *bb = NULL;
    HRESULT hr = sc->lpVtbl->GetBuffer(sc, idx, &IID_ID3D12Resource, (void **)&bb);
    sc3->lpVtbl->Release(sc3);
    if (FAILED(hr) || !bb) return;
    ID3D12Device *dev = NULL;
    if (FAILED(bb->lpVtbl->GetDevice(bb, &IID_ID3D12Device, (void **)&dev)) || !dev) { bb->lpVtbl->Release(bb); return; }
    int ok = sim_init(dev);
    dev->lpVtbl->Release(dev);
    if (!ok) { bb->lpVtbl->Release(bb); return; }

    g_alloc->lpVtbl->Reset(g_alloc);
    g_list->lpVtbl->Reset(g_list, g_alloc, NULL);
    D3D12_RESOURCE_BARRIER b = { 0 };
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = bb;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    b.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_DEST;
    g_list->lpVtbl->ResourceBarrier(g_list, 1, &b);
    D3D12_TEXTURE_COPY_LOCATION dst = { 0 }, src = { 0 };
    D3D12_RESOURCE_DESC d = { 0 };
    bb->lpVtbl->GetDesc(bb, &d);
    dst.pResource = bb; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.pResource = g_src; src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Footprint.Format = d.Format;
    src.PlacedFootprint.Footprint.Width = SRC_W;
    src.PlacedFootprint.Footprint.Height = SRC_H;
    src.PlacedFootprint.Footprint.Depth = 1;
    src.PlacedFootprint.Footprint.RowPitch = SRC_W * 4;
    if (d.Width >= SRC_W && d.Height >= SRC_H) {
        D3D12_BOX box = { 0, 0, 0, SRC_W, SRC_H, 1 };
        g_list->lpVtbl->CopyTextureRegion(g_list, &dst, 8, 8, 0, &src, &box);
    }
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter  = D3D12_RESOURCE_STATE_PRESENT;
    g_list->lpVtbl->ResourceBarrier(g_list, 1, &b);
    g_list->lpVtbl->Close(g_list);
    g_queue->lpVtbl->ExecuteCommandLists(g_queue, 1, (ID3D12CommandList **)&g_list);
    g_fence_value++;
    g_queue->lpVtbl->Signal(g_queue, g_fence, g_fence_value);
    HANDLE ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (ev) {
        g_fence->lpVtbl->SetEventOnCompletion(g_fence, g_fence_value, ev);
        if (WaitForSingleObject(ev, 5000) != WAIT_OBJECT_0)
            slog("draw: fence %llu did not signal in 5 s", (unsigned long long)g_fence_value);
        CloseHandle(ev);
    }
    bb->lpVtbl->Release(bb);
}

static HRESULT STDMETHODCALLTYPE sim_present(IDXGISwapChain *self, UINT sync, UINT flags) {
    LONG n = InterlockedIncrement(&g_calls);
    if (n <= 3 || (n % 50) == 0) slog("sim Present #%ld (waiting=%u flags=0x%x)", n, sync, flags);
    if (g_draw < 0) { const char *d = getenv("SIM_DRAW"); g_draw = (d && atoi(d) != 0); }
    if (g_draw) sim_draw_osd(self);
    return ((HRESULT (STDMETHODCALLTYPE *)(IDXGISwapChain *, UINT, UINT))g_prev_present)(self, sync, flags);
}

static HRESULT STDMETHODCALLTYPE sim_present1(IDXGISwapChain1 *self, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS *p) {
    LONG n = InterlockedIncrement(&g_calls);
    if (n <= 3) slog("sim Present1 #%ld", n);
    if (g_draw < 0) { const char *d = getenv("SIM_DRAW"); g_draw = (d && atoi(d) != 0); }
    if (g_draw) sim_draw_osd((IDXGISwapChain *)self);
    return ((HRESULT (STDMETHODCALLTYPE *)(IDXGISwapChain1 *, UINT, UINT, const DXGI_PRESENT_PARAMETERS *))g_prev_present1)(self, sync, flags, p);
}

__declspec(dllexport) void sim_attach(void *swapchain);

__declspec(dllexport) void sim_attach2(void *swapchain, void *queue) {
    g_game_queue = (ID3D12CommandQueue *)queue;
    slog("attach2: game queue %p", queue);
    sim_attach(swapchain);
}

__declspec(dllexport) void sim_attach(void *swapchain) {
    void **vt = *(void ***)swapchain;
    void **copy = (void **)malloc(sizeof(void *) * SIM_SLOTS);
    memcpy(copy, vt, sizeof(void *) * SIM_SLOTS);
    g_prev_present = copy[8];
    g_prev_present1 = copy[22];
    copy[8] = (void *)sim_present;
    copy[22] = (void *)sim_present1;
    *(void ***)swapchain = copy;
    slog("attached: Present was %p, now %p; Present1 was %p", g_prev_present, (void *)sim_present, g_prev_present1);
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID r) { (void)h; (void)r; if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(h); return TRUE; }
