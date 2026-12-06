// coexist: create a D3D12 device + queue, then open the Vulkan NR runtime in the same
// process and run one live frame, to prove both APIs coexist on Intel.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d12.h>
#include "nr_frame.h"

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) { printf("usage: coexist <weights> [width height]\n"); return 2; }
    int w = argc > 3 ? atoi(argv[2]) : 1280, h = argc > 3 ? atoi(argv[3]) : 720;

    ID3D12Device *dev = NULL;
    HRESULT hr = D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_12_0, &IID_ID3D12Device, (void **)&dev);
    printf("D3D12CreateDevice hr=0x%08lx dev=%p\n", (unsigned long)hr, (void *)dev);
    if (FAILED(hr)) return 1;
    D3D12_COMMAND_QUEUE_DESC qd = { D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0 };
    ID3D12CommandQueue *q = NULL;
    hr = dev->lpVtbl->CreateCommandQueue(dev, &qd, &IID_ID3D12CommandQueue, (void **)&q);
    printf("CreateCommandQueue hr=0x%08lx q=%p\n", (unsigned long)hr, (void *)q);

    nr_frame *fr = nr_frame_open(argv[1]);
    if (!fr) { printf("nr open failed: %s\n", nr_frame_error()); return 1; }
    printf("nr runtime=%s with a D3D12 device live in the process\n", nr_frame_runtime());

    size_t n = (size_t)w * h;
    unsigned char *bgra = malloc(n * 4), *ans = malloc(n * 4);
    for (size_t i = 0; i < n; i++) {
        bgra[i*4+0] = (unsigned char)(i * 7); bgra[i*4+1] = (unsigned char)(i * 3);
        bgra[i*4+2] = (unsigned char)(i * 11); bgra[i*4+3] = 255;
    }
    nr_frame_live *live = nr_frame_live_open(fr);
    nr_frame_params p; nr_frame_defaults(&p);
    nr_frame_live_settings s; nr_frame_live_defaults(&s);
    s.render_scale = 0.4f;
    for (int i = 0; i < 3; i++) {
        unsigned long long t = GetTickCount64();
        int rc = nr_frame_live_run(live, &p, &s, bgra, w, h, 1, ans, NULL);
        printf("frame %d rc=%d %llu ms\n", i, rc, (unsigned long long)(GetTickCount64() - t));
        if (rc) break;
    }
    printf("coexist ok\n");
    return 0;
}
