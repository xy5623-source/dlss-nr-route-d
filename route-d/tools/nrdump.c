// nrdump: run one frame through libnr_frame (whatever runtime it was built with).
// usage: nrdump <weights.safetensors> <in.bmp> <out.bmp> [scale]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <math.h>
#include "nr_frame.h"

static unsigned char *read_bmp(const char *path, int *w, int *h, int *bpp) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    unsigned char hdr[54];
    if (fread(hdr, 1, 54, f) != 54 || hdr[0] != 'B' || hdr[1] != 'M') { fclose(f); return NULL; }
    int off = *(int *)(hdr + 10);
    int width = *(int *)(hdr + 18);
    int height = *(int *)(hdr + 22);
    int bits = *(short *)(hdr + 28);
    int compression = *(int *)(hdr + 30);
    if (compression != 0 && compression != 3) { fclose(f); return NULL; }
    if (height < 0) height = -height;
    int stride = ((width * bits / 8) + 3) & ~3;
    unsigned char *px = malloc((size_t)stride * height);
    fseek(f, off, SEEK_SET);
    if (fread(px, 1, (size_t)stride * height, f) != (size_t)stride * height) { fclose(f); free(px); return NULL; }
    fclose(f);
    /* BMP rows are bottom-up; the library wants top-down. */
    unsigned char *row = malloc((size_t)stride);
    if (row) {
        for (int y = 0; y < height / 2; y++) {
            unsigned char *a = px + (size_t)y * stride;
            unsigned char *b = px + (size_t)(height - 1 - y) * stride;
            memcpy(row, a, (size_t)stride);
            memcpy(a, b, (size_t)stride);
            memcpy(b, row, (size_t)stride);
        }
        free(row);
    }
    *w = width; *h = height; *bpp = bits;
    return px;
}

static int write_bmp32(const char *path, const unsigned char *bgra, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int stride = w * 4;
    int size = stride * h;
    unsigned char hdr[54] = { 'B','M' };
    *(int *)(hdr + 2) = 54 + size;
    *(int *)(hdr + 10) = 54;
    *(int *)(hdr + 14) = 40;
    *(int *)(hdr + 18) = w;
    *(int *)(hdr + 22) = h;
    *(short *)(hdr + 26) = 1;
    *(short *)(hdr + 28) = 32;
    *(int *)(hdr + 34) = size;
    fwrite(hdr, 1, 54, f);
    // BMP rows are bottom-up; flip
    for (int y = h - 1; y >= 0; y--) fwrite(bgra + (size_t)y * stride, 1, stride, f);
    fclose(f);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: nrdump <weights> <in.bmp> <out.bmp> [scale]\n"); return 2; }
    float scale = argc > 4 ? (float)atof(argv[4]) : 0.0f;
    int w = 0, h = 0, bpp = 0;
    unsigned char *px = read_bmp(argv[2], &w, &h, &bpp);
    if (!px) { fprintf(stderr, "cannot read %s\n", argv[2]); return 2; }
    printf("image %dx%d %dbpp\n", w, h, bpp);

    float *colour = (float *)malloc(sizeof(float) * 3 * w * h);
    for (int i = 0; i < w * h; i++) {
        unsigned char b = px[(size_t)i * bpp / 8 + 0];
        unsigned char g = px[(size_t)i * bpp / 8 + 1];
        unsigned char r = px[(size_t)i * bpp / 8 + 2];
        colour[i * 3 + 0] = r / 255.0f;
        colour[i * 3 + 1] = g / 255.0f;
        colour[i * 3 + 2] = b / 255.0f;
    }

    ULONGLONG t0 = GetTickCount64();
    nr_frame *fr = nr_frame_open(argv[1]);
    if (!fr) { fprintf(stderr, "open failed: %s\n", nr_frame_error()); return 1; }
    printf("runtime=%s prepared=%d weights=%zu\n", nr_frame_runtime(), nr_frame_prepared(fr),
           nr_frame_weights_count(fr));
    printf("open_ms=%llu\n", (unsigned long long)(GetTickCount64() - t0));

    nr_frame_params p; nr_frame_defaults(&p);
    float *out = (float *)malloc(sizeof(float) * 3 * w * h);
    int rc = nr_frame_update(fr, colour, h, w, NULL, NULL, &p, out, NULL);
    if (rc != 0) { fprintf(stderr, "update failed rc=%d: %s\n", rc, nr_frame_error()); return 1; }
    printf("split in=%.1f gpu=%.1f out=%.1f ms\n", nr_frame_split(fr, 0) * 1000.0,
           nr_frame_split(fr, 1) * 1000.0, nr_frame_split(fr, 2) * 1000.0);

    unsigned char *bp = malloc((size_t)w * h * 4);
    for (int i = 0; i < w * h; i++) {
        float r = out[i * 3 + 0], g = out[i * 3 + 1], b = out[i * 3 + 2];
        int ri = (int)(r * 255.0f + 0.5f), gi = (int)(g * 255.0f + 0.5f), bi = (int)(b * 255.0f + 0.5f);
        bp[i * 4 + 0] = (unsigned char)(bi < 0 ? 0 : bi > 255 ? 255 : bi);
        bp[i * 4 + 1] = (unsigned char)(gi < 0 ? 0 : gi > 255 ? 255 : gi);
        bp[i * 4 + 2] = (unsigned char)(ri < 0 ? 0 : ri > 255 ? 255 : ri);
        bp[i * 4 + 3] = 255;
    }
    if (write_bmp32(argv[3], bp, w, h)) { fprintf(stderr, "cannot write\n"); return 1; }

    double se = 0; long n = 0;
    for (int i = 0; i < w * h * 3; i++) { double d = out[i] - colour[i]; se += d * d; n++; }
    printf("rmse_vs_input=%.5f\n", sqrt(se / n));
    nr_frame_close(fr);
    return 0;
}
