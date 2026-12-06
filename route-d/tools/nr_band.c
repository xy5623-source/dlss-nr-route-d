/* nr_band: time the host passes on their own, against a plain memcpy of the same bytes.
 * The frame profile says where they sit in a frame; this says whether there is anything
 * left to win: a pass already near memcpy speed has no SIMD to give. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "nr_image.h"

static double now(void) {
    LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

int main(int argc, char **argv) {
    int w = argc > 1 ? atoi(argv[1]) : 1920, h = argc > 2 ? atoi(argv[2]) : 1080;
    int reps = argc > 3 ? atoi(argv[3]) : 20;
    size_t n = (size_t)w * h;
    unsigned char *src = malloc(n * 4), *dst = malloc(n * 4);
    float *rgb = malloc(n * 3 * sizeof(float));
    float *rgb2 = malloc(n * 3 * sizeof(float));
    if (!src || !dst || !rgb || !rgb2) return 2;
    for (size_t i = 0; i < n * 4; ++i) src[i] = (unsigned char)(i * 37u);

    /* warm the pool and the pages */
    nr_decode8(src, n, 1, rgb);
    memcpy(dst, src, n * 4);

    double t0 = now();
    for (int r = 0; r < reps; ++r) nr_decode8(src, n, 1, rgb);
    double dec = (now() - t0) / reps;

    t0 = now();
    for (int r = 0; r < reps; ++r) memcpy(dst, src, n * 4);
    double cp8 = (now() - t0) / reps;

    t0 = now();
    for (int r = 0; r < reps; ++r) memcpy(rgb2, rgb, n * 3 * sizeof(float));
    double cp32 = (now() - t0) / reps;

    /* what a decode would cost at memcpy speed: read 4 bytes, write 12 a pixel */
    double move8 = (double)n * 4.0 * 2.0, move32 = (double)n * 3.0 * 4.0 * 2.0;
    printf("%dx%d  decode %.3f ms (%.1f GB/s moved)  memcpy4 %.3f ms (%.1f GB/s)  memcpyfloat %.3f ms (%.1f GB/s)\n",
           w, h, dec, (move8 + (double)n * 12.0) / dec / 1e6, cp8, move8 / cp8 / 1e6,
           cp32, move32 / cp32 / 1e6);
    return 0;
}