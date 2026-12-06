// nrlive: drive nr_frame_live_run on a BMP for N frames, timing each.
// usage: nrlive <weights> <in.bmp> <out.bmp> <scale> [frames]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "nr_frame.h"

static unsigned char *read_bmp(const char *path, int *w, int *h, int *bpp) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    unsigned char hdr[54];
    if (fread(hdr, 1, 54, f) != 54) { fclose(f); return NULL; }
    int off = *(int *)(hdr + 10), width = *(int *)(hdr + 18), height = *(int *)(hdr + 22);
    int bits = *(short *)(hdr + 28);
    if (height < 0) height = -height;
    int stride = ((width * bits / 8) + 3) & ~3;
    unsigned char *px = malloc((size_t)stride * height);
    fseek(f, off, SEEK_SET);
    if (fread(px, 1, (size_t)stride * height, f) != (size_t)stride * height) { fclose(f); free(px); return NULL; }
    fclose(f);
    /* BMP rows are bottom-up and the library wants top-down, as nrdump does: without this the
     * frame goes in upside down and comes back the same way, which looks like a 13 dB match */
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
    *w = width; *h = height; *bpp = bits; return px;
}
static int write_bmp32(const char *path, const unsigned char *bgra, int w, int h) {
    FILE *f = fopen(path, "wb"); if (!f) return -1;
    int stride = w * 4, size = stride * h;
    unsigned char hdr[54] = { 'B','M' };
    *(int *)(hdr + 2) = 54 + size; *(int *)(hdr + 10) = 54; *(int *)(hdr + 14) = 40;
    *(int *)(hdr + 18) = w; *(int *)(hdr + 22) = h; *(short *)(hdr + 26) = 1; *(short *)(hdr + 28) = 32;
    *(int *)(hdr + 34) = size;
    fwrite(hdr, 1, 54, f);
    for (int y = h - 1; y >= 0; y--) fwrite(bgra + (size_t)y * stride, 1, stride, f);
    fclose(f); return 0;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    if (argc < 5) { fprintf(stderr, "usage: nrlive <weights> <in.bmp> <out.bmp> <scale> [frames]\n"); return 2; }
    float scale = (float)atof(argv[4]);
    int frames = argc > 5 ? atoi(argv[5]) : 6;
    int w = 0, h = 0, bpp = 0;
    unsigned char *px = read_bmp(argv[2], &w, &h, &bpp);
    if (!px) { fprintf(stderr, "cannot read\n"); return 2; }
    size_t n = (size_t)w * h;
    unsigned char *bgra = malloc(n * 4), *answer = malloc(n * 4);
    for (size_t i = 0; i < n; i++) {
        bgra[i*4+0] = px[i*bpp/8+0]; bgra[i*4+1] = px[i*bpp/8+1];
        bgra[i*4+2] = px[i*bpp/8+2]; bgra[i*4+3] = 255;
    }
    unsigned long long t0 = GetTickCount64();
    nr_frame *fr = nr_frame_open(argv[1]);
    if (!fr) { fprintf(stderr, "open: %s\n", nr_frame_error()); return 1; }
    printf("runtime=%s %dx%d\n", nr_frame_runtime(), w, h);
    nr_frame_live *live = nr_frame_live_open(fr);
    if (!live) { fprintf(stderr, "live_open failed: %s\n", nr_frame_error()); return 1; }
    printf("live_open ok\n"); fflush(stdout);
    /* PROFILE=1: per-pass device timestamps and the host-side split (decode, resample,
     * features, noise, graph, compose), summarised after the loop as one line. Off by
     * default: the timestamps cost a query pair on every pass. */
    int prof = 0;
    { const char *pr = getenv("PROFILE"); prof = pr && pr[0] && pr[0] != '0'; }
    if (prof) nr_frame_profile(1);
    nr_frame_params p; nr_frame_defaults(&p);
    { float blend = 0.0f; if (!nr_frame_blend_scale(fr, &blend)) p.blend_scale = blend; }
    /* MIN_EXTENT overrides the floor (default 320, the library's own minimum 128): the geometry
     * probe says where it does and does not change the network extent. */
    { const char *me = getenv("MIN_EXTENT"); if (me) p.min_extent = atoi(me); }
    /* the same knobs the hook exposes (NR_DETAIL / NR_COLOUR / NR_HOLD), so the bench can measure
     * what moving them away from 1 costs: the library drops its fused detail+colour pass then */
    { const char *d = getenv("DETAIL"); if (d && d[0]) p.detail_strength = (float)atof(d); }
    { const char *c = getenv("COLOUR"); if (c && c[0]) p.colour_strength = (float)atof(c); }
    { const char *h = getenv("HOLD");   if (h && h[0]) p.hold = (float)atof(h); }
    { const char *tp = getenv("TEMPORAL"); if (tp && tp[0]) p.history_confidence = (float)atof(tp); }
    nr_frame_live_settings s; nr_frame_live_defaults(&s);
    s.render_scale = scale;
    printf("open_ms=%llu min_extent=%d detail=%.2f colour=%.2f hold=%.2f\n",
           (unsigned long long)(GetTickCount64() - t0), p.min_extent, p.detail_strength,
           p.colour_strength, p.hold);
    /* QPC, not GetTickCount64: a 1 ms tick cannot resolve the differences between two scales
     * that are a millisecond and a half apart. */
    LARGE_INTEGER qf; QueryPerformanceFrequency(&qf);
    for (int i = 0; i < frames; i++) {
        nr_frame_live_report rep;
        LARGE_INTEGER a, c;
        QueryPerformanceCounter(&a);
        int rc = nr_frame_live_run(live, &p, &s, bgra, w, h, 1, answer, &rep);
        QueryPerformanceCounter(&c);
        double ms = (double)(c.QuadPart - a.QuadPart) * 1000.0 / (double)qf.QuadPart;
        if (rc != 0) { fprintf(stderr, "run rc=%d: %s\n", rc, nr_frame_error()); return 1; }
        fflush(stdout);
        printf("frame %d: %.2f ms  net %dx%d (from %dx%d)  cut=%.4f change=%.4f\n", i, ms,
               rep.network_width, rep.network_height, rep.render_width, rep.render_height, rep.cut, rep.change);
    }
    if (prof) {
        char pb[1024];
        if (nr_frame_profile_text(pb, sizeof pb)) printf("PROFILE %s\n", pb);
    }
    write_bmp32(argv[3], answer, w, h);
    nr_frame_live_close(live); nr_frame_close(fr);
    return 0;
}
