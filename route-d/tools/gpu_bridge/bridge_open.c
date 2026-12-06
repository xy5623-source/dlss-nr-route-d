/* bridge_open -- what does opening a backend actually cost, and does it change when the
 * process already holds a Direct3D 12 device (which is the hook's situation)?
 *
 *   bridge_open [vulkan|d3d12] [withd3d]
 *
 * Times, separately: LoadLibrary, the device creation, the close, and a second open+close.
 * With `withd3d` a plain Direct3D 12 device and queue are created first and left live, the
 * way a game holds one when our Vulkan device is built beside it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d12.h>
#include "gpu_bridge.h"

static double now_ms(void)
{
	LARGE_INTEGER f, c; static LARGE_INTEGER freq;
	if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
	QueryPerformanceCounter(&c); f = freq;
	return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	const char *which = argc > 1 ? argv[1] : "vulkan";
	int withd3d = argc > 2 && strcmp(argv[2], "withd3d") == 0;

	ID3D12Device *dev = NULL;
	ID3D12CommandQueue *q = NULL;
	if (withd3d) {
		double t0 = now_ms();
		HRESULT hr = D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_12_0, &IID_ID3D12Device, (void **)&dev);
		if (FAILED(hr)) { printf("D3D12CreateDevice hr=0x%08lx\n", (unsigned long)hr); return 1; }
		D3D12_COMMAND_QUEUE_DESC qd = { D3D12_COMMAND_LIST_TYPE_DIRECT, 0, 0, 0 };
		dev->lpVtbl->CreateCommandQueue(dev, &qd, &IID_ID3D12CommandQueue, (void **)&q);
		printf("d3d12 device+queue live, created in %.1f ms\n", now_ms() - t0);
	}

	double t0 = now_ms();
	int rc = gb_open(which);
	double open1 = now_ms() - t0;
	if (rc) { printf("open FAIL(%d): %s\n", rc, gb_error()); return 1; }
	printf("%-7s open: total=%.1f load=%.1f device=%.1f  (%s)\n", which, open1, gb_ms_load(), gb_ms_device(), gb_caps_get()->device);

	t0 = now_ms(); gb_close(); double close1 = now_ms() - t0;
	t0 = now_ms(); rc = gb_open(which); double open2 = now_ms() - t0;
	if (rc) { printf("second open FAIL(%d): %s\n", rc, gb_error()); return 1; }
	t0 = now_ms(); gb_close(); double close2 = now_ms() - t0;
	printf("%-7s again: open=%.1f (load=%.1f device=%.1f) close=%.1f / first close=%.1f\n",
	       which, open2, gb_ms_load(), gb_ms_device(), close2, close1);

	if (q) q->lpVtbl->Release(q);
	if (dev) dev->lpVtbl->Release(dev);
	return 0;
}
