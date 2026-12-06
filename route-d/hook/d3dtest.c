// d3dtest: minimal DX12 app -- presents a scrolled image on a flip-model swapchain.
// Upload texture creation is E_INVALIDARG on this driver, so the image goes through an
// upload buffer into a DEFAULT texture once, then is copied per frame.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>

static ID3D12Device *g_dev;
static ID3D12CommandQueue *g_queue;
static IDXGISwapChain3 *g_swap;
static ID3D12Resource *g_tex;      // DEFAULT texture with the source image
static ID3D12Resource *g_upload;   // upload buffer holding the pixels
static ID3D12CommandAllocator *g_alloc;
static ID3D12GraphicsCommandList *g_list;
static ID3D12Fence *g_fence;
static HANDLE g_event;
static UINT64 g_fence_value;
static int g_w = 1280, g_h = 720;
static UINT g_src_w, g_src_h;
static FILE *g_log;
static ID3D12InfoQueue *g_iq;      // only when D3D12_DEBUG=1 and the layer came up
static void logf_(const char *fmt, ...);   // defined below, used by the message dump

/* The debug layer stores what it objected to; dump only the loud severities, and clear what we
 * printed so a long run does not fill the queue. Without this the device-removed after a resize
 * is just an HRESULT with no reason attached (LOG 86). */
static void dump_debug_messages(const char *tag) {
    if (!g_iq) return;
    UINT64 n = g_iq->lpVtbl->GetNumStoredMessages(g_iq);
    for (UINT64 i = 0; i < n; i++) {
        SIZE_T len = 0;
        if (FAILED(g_iq->lpVtbl->GetMessage(g_iq, i, NULL, &len)) || !len) continue;
        D3D12_MESSAGE *m = (D3D12_MESSAGE *)malloc(len);
        if (!m) continue;
        if (SUCCEEDED(g_iq->lpVtbl->GetMessage(g_iq, i, m, &len)) &&
            (m->Severity == D3D12_MESSAGE_SEVERITY_ERROR || m->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION))
            logf_("dbg[%s] sev=%d id=%d: %.400s", tag, (int)m->Severity, (int)m->ID,
                  m->pDescription ? (const char *)m->pDescription : "(no text)");
        free(m);
    }
    g_iq->lpVtbl->ClearStoredMessages(g_iq);
}

static void logf_(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    if (g_log) { vfprintf(g_log, fmt, ap); fprintf(g_log, "\n"); fflush(g_log); }
    va_end(ap);
}

static unsigned char *read_bmp(const char *path, int *w, int *h) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    unsigned char hdr[54];
    if (fread(hdr, 1, 54, f) != 54) { fclose(f); return NULL; }
    int off = *(int *)(hdr + 10), width = *(int *)(hdr + 18), height = *(int *)(hdr + 22);
    int bits = *(short *)(hdr + 28); if (height < 0) height = -height;
    int stride = ((width * bits / 8) + 3) & ~3;
    unsigned char *px = malloc((size_t)stride * height);
    fseek(f, off, SEEK_SET);
    if (fread(px, 1, (size_t)stride * height, f) != (size_t)stride * height) { fclose(f); free(px); return NULL; }
    fclose(f); *w = width; *h = height; return px;
}

static volatile LONG g_pending_resize;
static UINT g_new_w, g_new_h;

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_KEYDOWN && w == VK_ESCAPE) PostQuitMessage(0);
    if (m == WM_DESTROY) PostQuitMessage(0);
    if (m == WM_SIZE && w != SIZE_MINIMIZED) {
        g_new_w = LOWORD(l); g_new_h = HIWORD(l);
        InterlockedExchange(&g_pending_resize, 1);
    }
    return DefWindowProcA(h, m, w, l);
}

static ID3D12InfoQueue *g_iq;
static void drain_debug(void) {
    if (!g_iq) return;
    UINT64 n = g_iq->lpVtbl->GetNumStoredMessages(g_iq);
    for (UINT64 i = 0; i < n; i++) {
        SIZE_T len = 0;
        if (FAILED(g_iq->lpVtbl->GetMessage(g_iq, i, &len, NULL))) continue;
        D3D12_MESSAGE *m = (D3D12_MESSAGE *)malloc(len);
        if (m && SUCCEEDED(g_iq->lpVtbl->GetMessage(g_iq, i, &len, m)))
            logf_("D3D12: [%d] %s", (int)m->Severity, m->pDescription);
        free(m);
    }
    g_iq->lpVtbl->ClearStoredMessages(g_iq);
}

static void wait_gpu(void) {
    g_fence_value++;
    g_queue->lpVtbl->Signal(g_queue, g_fence, g_fence_value);
    if (g_fence->lpVtbl->GetCompletedValue(g_fence) < g_fence_value) {
        g_fence->lpVtbl->SetEventOnCompletion(g_fence, g_fence_value, g_event);
        WaitForSingleObject(g_event, INFINITE);
    }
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

int main(int argc, char **argv) {
    g_log = fopen("d3dtest.log", "w");
    logf_("start argc=%d", argc);
    if (argc < 2) { printf("usage: d3dtest <image.bmp>\n"); return 2; }
    int sw = 0, sh = 0;
    /* Optional: resize the swapchain once, 60 frames in. The hook's resize path is its own code
     * path (ResizeBuffers closes the live session, the next frame reopens it) and nothing else
     * in the gate reaches it -- a bug there once left DLSS-NR off for the whole process while
     * every other check stayed green (LOG 85). */
    UINT auto_w = 0, auto_h = 0;
    if (argc >= 4) { auto_w = (UINT)atoi(argv[2]); auto_h = (UINT)atoi(argv[3]); }
    int auto_done = 0;
    unsigned char *src = read_bmp(argv[1], &sw, &sh);
    if (!src) { logf_("cannot read bmp"); return 2; }
    g_src_w = (UINT)sw; g_src_h = (UINT)sh;
    logf_("source %dx%d", sw, sh);

    WNDCLASSA wc = { 0 };
    wc.lpfnWndProc = wndproc; wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "d3dtest"; wc.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    RegisterClassA(&wc);
    RECT r = { 0, 0, g_w, g_h };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowA("d3dtest", "d3dtest - DLSS-NR hook target", WS_OVERLAPPEDWINDOW,
                              CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                              NULL, NULL, wc.hInstance, NULL);
    ShowWindow(hwnd, SW_SHOW);

    { const char *dbg = getenv("D3D12_DEBUG");
      if (dbg && atoi(dbg) != 0) {
          ID3D12Debug *d = NULL;
          if (SUCCEEDED(D3D12GetDebugInterface(&IID_ID3D12Debug, (void **)&d)) && d) {
              d->lpVtbl->EnableDebugLayer(d);
              d->lpVtbl->Release(d);
              logf_("debug layer on");
          } else {
              logf_("debug layer unavailable (d3d12sdklayers.dll?)");
          }
      } }

    IDXGIFactory2 *factory = NULL;
    CreateDXGIFactory2(0, &IID_IDXGIFactory2, (void **)&factory);
    HRESULT hr = D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_12_0, &IID_ID3D12Device, (void **)&g_dev);
    logf_("device hr=0x%08lx", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    if (getenv("D3D12_DEBUG") && atoi(getenv("D3D12_DEBUG")) != 0) {
        if (SUCCEEDED(g_dev->lpVtbl->QueryInterface(g_dev, &IID_ID3D12InfoQueue, (void **)&g_iq)) && g_iq) {
            g_iq->lpVtbl->SetMessageCountLimit(g_iq, 200);
            logf_("info queue attached");
        }
    }

    D3D12_COMMAND_QUEUE_DESC qd = { D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0 };
    g_dev->lpVtbl->CreateCommandQueue(g_dev, &qd, &IID_ID3D12CommandQueue, (void **)&g_queue);
    g_dev->lpVtbl->CreateCommandAllocator(g_dev, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                          &IID_ID3D12CommandAllocator, (void **)&g_alloc);
    g_dev->lpVtbl->CreateCommandList(g_dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_alloc, NULL,
                                     &IID_ID3D12GraphicsCommandList, (void **)&g_list);
    g_dev->lpVtbl->CreateFence(g_dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&g_fence);
    g_event = CreateEventA(NULL, FALSE, FALSE, NULL);

    DXGI_SWAP_CHAIN_DESC1 sd = { 0 };
    sd.Width = g_w; sd.Height = g_h; sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 3; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain1 *sc1 = NULL;
    hr = factory->lpVtbl->CreateSwapChainForHwnd(factory, (IUnknown *)g_queue, hwnd, &sd, NULL, NULL, &sc1);
    logf_("swapchain hr=0x%08lx", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    hr = sc1->lpVtbl->QueryInterface(sc1, &IID_IDXGISwapChain3, (void **)&g_swap);
    logf_("qi swapchain3 hr=0x%08lx", (unsigned long)hr);

    // upload buffer with the pixels
    D3D12_RESOURCE_DESC rb = { 0 };
    rb.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rb.Width = (UINT64)g_src_w * g_src_h * 4; rb.Height = 1; rb.DepthOrArraySize = 1; rb.MipLevels = 1;
    rb.Format = DXGI_FORMAT_UNKNOWN; rb.SampleDesc.Count = 1; rb.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES up = { 0 }; up.Type = D3D12_HEAP_TYPE_UPLOAD;
    hr = g_dev->lpVtbl->CreateCommittedResource(g_dev, &up, D3D12_HEAP_FLAG_NONE, &rb,
                                                D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                                                &IID_ID3D12Resource, (void **)&g_upload);
    logf_("upload buffer hr=0x%08lx", (unsigned long)hr);
    unsigned char *map = NULL;
    D3D12_RANGE rr = { 0, 0 };
    g_upload->lpVtbl->Map(g_upload, 0, &rr, (void **)&map);
    for (UINT y = 0; y < g_src_h; y++)
        memcpy(map + (size_t)y * g_src_w * 4, src + (size_t)y * ((g_src_w * 4 + 3) & ~3), g_src_w * 4);
    logf_("mapped and filled");

    // DEFAULT texture + one copy from the buffer
    D3D12_RESOURCE_DESC td = { 0 };
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = g_src_w; td.Height = g_src_h; td.DepthOrArraySize = 1; td.MipLevels = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
    D3D12_HEAP_PROPERTIES dp = { 0 }; dp.Type = D3D12_HEAP_TYPE_DEFAULT;
    hr = g_dev->lpVtbl->CreateCommittedResource(g_dev, &dp, D3D12_HEAP_FLAG_NONE, &td,
                                                D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                &IID_ID3D12Resource, (void **)&g_tex);
    logf_("default tex hr=0x%08lx", (unsigned long)hr);
    if (FAILED(hr)) return 1;

    g_alloc->lpVtbl->Reset(g_alloc);
    g_list->lpVtbl->Reset(g_list, g_alloc, NULL);
    D3D12_TEXTURE_COPY_LOCATION dst = { 0 }, s = { 0 };
    dst.pResource = g_tex; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    s.pResource = g_upload; s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    s.PlacedFootprint.Footprint.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    s.PlacedFootprint.Footprint.Width = g_src_w;
    s.PlacedFootprint.Footprint.Height = g_src_h;
    s.PlacedFootprint.Footprint.Depth = 1;
    s.PlacedFootprint.Footprint.RowPitch = g_src_w * 4;
    g_list->lpVtbl->CopyTextureRegion(g_list, &dst, 0, 0, 0, &s, NULL);
    barrier(g_tex, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
    g_list->lpVtbl->Close(g_list);
    g_queue->lpVtbl->ExecuteCommandLists(g_queue, 1, (ID3D12CommandList **)&g_list);
    wait_gpu();
    logf_("initial copy done");

    printf("running; ESC to quit\n");
    MSG msg = { 0 };
    int frames = 0;
    while (msg.message != WM_QUIT) {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg); DispatchMessageA(&msg);
        }
        if (auto_w && auto_h && !auto_done && frames >= 60) {
            auto_done = 1;
            g_new_w = auto_w; g_new_h = auto_h;
            InterlockedExchange(&g_pending_resize, 1);
            logf_("auto resize requested at frame=%d", frames);
        }
        if (InterlockedExchange(&g_pending_resize, 0)) {
            if (g_new_w && g_new_h) {
                wait_gpu();
                logf_("resize -> %ux%u", g_new_w, g_new_h);
                HRESULT rh = g_swap->lpVtbl->ResizeBuffers(g_swap, 0, g_new_w, g_new_h,
                                                           DXGI_FORMAT_UNKNOWN, 0);
                logf_("ResizeBuffers(%ux%u) hr=0x%08lx", g_new_w, g_new_h, (unsigned long)rh);
                g_w = (int)g_new_w; g_h = (int)g_new_h;
            }
        }
        /* Optional: load a stand-in overlay late, the way RTSS injects (its InjectionDelay is
         * 15 s), and let it wrap Present. The order then is game -> overlay -> hook -> DXGI,
         * which is the arrangement the RTSS freeze happened in (LOG 22). */
        {
            static int late_done;
            const char *late = getenv("D3DTEST_LATE_DLL");
            if (!late_done && late && late[0] && frames >= 90) {
                late_done = 1;
                HMODULE m = LoadLibraryA(late);
                logf_("late dll %s -> %p err=%lu", late, (void *)m, GetLastError());
                if (m) {
                    /* attach2 also hands over the queue the frame is presented on, which is where
                     * RTSS draws its OSD (a pass on the game's own queue, not one of its own) */
                    void (*attach2)(void *, void *) = (void (*)(void *, void *))GetProcAddress(m, "sim_attach2");
                    void (*attach)(void *) = (void (*)(void *))GetProcAddress(m, "sim_attach");
                    /* D3DTEST_LATE_OWNQUEUE=1 hands over no queue, so the overlay has to create
                     * one -- the case where an overlay's own queue used to become the hook's */
                    const char *own = getenv("D3DTEST_LATE_OWNQUEUE");
                    if (attach2 && attach && !(own && atoi(own) != 0)) { attach2(g_swap, g_queue); logf_("late attach2 done"); }
                    else if (attach) { attach(g_swap); logf_("late attach (no queue) done"); }
                    else logf_("late dll has no sim_attach");
                }
            }
        }
        UINT idx = g_swap->lpVtbl->GetCurrentBackBufferIndex(g_swap);
        ID3D12Resource *bb = NULL;
        g_swap->lpVtbl->GetBuffer(g_swap, idx, &IID_ID3D12Resource, (void **)&bb);

        g_alloc->lpVtbl->Reset(g_alloc);
        g_list->lpVtbl->Reset(g_list, g_alloc, NULL);
        barrier(bb, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION d2 = { 0 }, s2 = { 0 };
        d2.pResource = bb; d2.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        s2.pResource = g_tex; s2.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        /* after a resize the backbuffer can be smaller than the source texture, and copying the
         * whole source is an invalid call (the debug layer said so: id 858). Copy the overlap. */
        D3D12_BOX box = { 0, 0, 0, (UINT)g_src_w, (UINT)g_src_h, 1 };
        if ((UINT)g_w < box.right) box.right = (UINT)g_w;
        if ((UINT)g_h < box.bottom) box.bottom = (UINT)g_h;
        g_list->lpVtbl->CopyTextureRegion(g_list, &d2, 0, 0, 0, &s2, &box);
        /* D3DTEST_TICK=1: a 32x32 block that walks every frame -- 0.1 % of a 720p frame, which is
         * the shape of a game UI updating while everything else stands still. It is the case the
         * hook's static-frame reuse has to let through (LOG 103). */
        {
            const char *tk = getenv("D3DTEST_TICK");
            if (tk && atoi(tk) != 0) {
                UINT bx = (UINT)((frames * 7) % (int)(g_w > 40 ? g_w - 32 : 1));
                UINT by = (UINT)((frames * 3) % (int)(g_h > 40 ? g_h - 32 : 1));
                /* the block must carry DIFFERENT pixels than the frame already has, or nothing
                 * changes: read it from an offset half a screen away */
                UINT sx = (bx + 320 < g_src_w) ? bx + 320 : 0;
                UINT sy = (by + 180 < g_src_h) ? by + 180 : 0;
                D3D12_BOX tb = { sx, sy, 0, sx + 32, sy + 32, 1 };
                if (tb.right > (UINT)g_src_w) tb.right = (UINT)g_src_w;
                if (tb.bottom > (UINT)g_src_h) tb.bottom = (UINT)g_src_h;
                if (tb.right > sx && tb.bottom > sy)
                    g_list->lpVtbl->CopyTextureRegion(g_list, &d2, bx, by, 0, &s2, &tb);
            }
        }
        barrier(bb, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
        g_list->lpVtbl->Close(g_list);
        g_queue->lpVtbl->ExecuteCommandLists(g_queue, 1, (ID3D12CommandList **)&g_list);
        g_swap->lpVtbl->Present(g_swap, 1, 0);
        wait_gpu();
        bb->lpVtbl->Release(bb);
        if ((++frames % 120) == 0) { logf_("frames=%d", frames); dump_debug_messages("loop"); }
        /* D3DTEST_FRAMES=n stops the loop, so a test run is bounded and does not need a kill */
        {
            const char *lim = getenv("D3DTEST_FRAMES");
            if (lim && atoi(lim) > 0 && frames >= atoi(lim)) { logf_("frame limit %d reached", frames); break; }
        }
    }
    dump_debug_messages("exit");
    logf_("exit frames=%d", frames);
    return 0;
}
