// nrhead: the graph's halves, for aligning against the Python reference (stage 3).
//
//   nrhead features <weights> <in.bmp> <out.f32>        features at the network extent (nh, nw, 16)
//   nrhead head     <weights> <in.bmp> <out.f32>        head at the colour extent (h, w, 4)
//   nrhead run      <weights> <features.f32> <out.f32>  head from given features (nh, nw, 16)
//
// .f32 files: "NRHD" then three int32 (height, width, channels), then the floats, row-major.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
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

static float *colour_from_bmp(const char *path, int *h, int *w) {
    int bpp = 0;
    unsigned char *px = read_bmp(path, w, h, &bpp);
    if (!px) return NULL;
    float *colour = (float *)malloc(sizeof(float) * 3 * (size_t)(*w) * (*h));
    for (int i = 0; i < (*w) * (*h); i++) {
        unsigned char b = px[(size_t)i * bpp / 8 + 0];
        unsigned char g = px[(size_t)i * bpp / 8 + 1];
        unsigned char r = px[(size_t)i * bpp / 8 + 2];
        colour[i * 3 + 0] = r / 255.0f;
        colour[i * 3 + 1] = g / 255.0f;
        colour[i * 3 + 2] = b / 255.0f;
    }
    free(px);
    return colour;
}

static int write_f32(const char *path, const float *data, int h, int w, int c) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    char magic[4] = { 'N', 'R', 'H', 'D' };
    int dims[3] = { h, w, c };
    fwrite(magic, 1, 4, f);
    fwrite(dims, sizeof(int), 3, f);
    fwrite(data, sizeof(float), (size_t)h * w * c, f);
    fclose(f);
    return 0;
}

static float *read_f32(const char *path, int *h, int *w, int *c) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char magic[4];
    int dims[3];
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "NRHD", 4) || fread(dims, sizeof(int), 3, f) != 3) {
        fclose(f);
        return NULL;
    }
    *h = dims[0]; *w = dims[1]; *c = dims[2];
    float *data = (float *)malloc(sizeof(float) * (size_t)(*h) * (*w) * (*c));
    if (!data || fread(data, sizeof(float), (size_t)(*h) * (*w) * (*c), f) != (size_t)(*h) * (*w) * (*c)) {
        free(data);
        fclose(f);
        return NULL;
    }
    fclose(f);
    return data;
}

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr, "usage: nrhead features|head|run <weights> <in> <out.f32>\n");
        return 2;
    }
    const char *mode = argv[1];
    nr_frame_params p;
    nr_frame_defaults(&p);
    nr_frame *fr = nr_frame_open(argv[2]);
    if (!fr) { fprintf(stderr, "open failed: %s\n", nr_frame_error()); return 1; }
    int rc = 0;
    if (!strcmp(mode, "features") || !strcmp(mode, "head")) {
        int h = 0, w = 0;
        float *colour = colour_from_bmp(argv[3], &h, &w);
        if (!colour) { fprintf(stderr, "cannot read %s\n", argv[3]); nr_frame_close(fr); return 2; }
        if (!strcmp(mode, "features")) {
            int nh = 0, nw = 0;
            nr_frame_geometry(h, w, &nh, &nw);
            float *features = (float *)malloc(sizeof(float) * (size_t)nh * nw * 16);
            rc = nr_frame_features(fr, colour, h, w, NULL, &p, features);
            if (!rc) rc = write_f32(argv[4], features, nh, nw, 16);
            printf("features %dx%d from %s: rc=%d\n", nh, nw, argv[3], rc);
            free(features);
        } else {
            float *head = (float *)malloc(sizeof(float) * (size_t)h * w * 4);
            rc = nr_frame_head(fr, colour, h, w, NULL, NULL, &p, head);
            if (!rc) rc = write_f32(argv[4], head, h, w, 4);
            printf("head %dx%d from %s: rc=%d\n", h, w, argv[3], rc);
            free(head);
        }
        free(colour);
    } else if (!strcmp(mode, "run")) {
        int nh = 0, nw = 0, nc = 0;
        float *features = read_f32(argv[3], &nh, &nw, &nc);
        if (!features || nc != 16) { fprintf(stderr, "cannot read %s as (h,w,16)\n", argv[3]); nr_frame_close(fr); return 2; }
        float *head = (float *)malloc(sizeof(float) * (size_t)nh * nw * 4);
        rc = nr_frame_run_features(fr, features, nh, nw, head);
        if (!rc) rc = write_f32(argv[4], head, nh, nw, 4);
        printf("run %dx%d: rc=%d\n", nh, nw, rc);
        free(head);
        free(features);
    } else {
        fprintf(stderr, "unknown mode %s\n", mode);
        nr_frame_close(fr);
        return 2;
    }
    if (rc) fprintf(stderr, "error: %s\n", nr_frame_error());
    nr_frame_close(fr);
    return rc ? 1 : 0;
}
