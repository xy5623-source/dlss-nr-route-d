// enc_test.c -- check the SSE2 conversions against the scalar ones, and time them.
//
// Cases that matter: random data, the ends of each field (0, 255, 1023), pixel counts
// that are not a multiple of four (the scalar tail), and buffers that are not 16-byte
// aligned. Any mismatch is a bug in one of the two implementations.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../hook/encode.h"

static double now_ms(void) {
    return (double)clock() * 1000.0 / CLOCKS_PER_SEC;
}

static int failures;

static void check(const char *what, int count, int offset, int weird) {
    size_t n = (size_t)count;
    unsigned char *bgra = malloc(n * 4 + 16);
    unsigned *r10a = malloc(n * 4 + 16), *r10b = malloc(n * 4 + 16);
    unsigned char *deca = malloc(n * 4 + 16), *decb = malloc(n * 4 + 16);
    unsigned char *s = bgra + offset;
    unsigned *a = (unsigned *)((char *)r10a + offset), *b = (unsigned *)((char *)r10b + offset);
    unsigned char *da = deca + offset, *db = decb + offset;

    for (size_t i = 0; i < n * 4; i++) {
        if (weird) {
            unsigned char v = (unsigned char)((i % 8) * 36);   /* 0,36,...,252 plus wraps */
            s[i] = v;
        } else {
            s[i] = (unsigned char)(rand() & 0xFF);
        }
    }
    for (size_t i = 0; i < n; i++) {
        if (weird) { s[i*4+0] = 0; s[i*4+1] = 255; s[i*4+2] = (unsigned char)(i & 255); }
        s[i*4+3] = 255;
    }

    enc_encode_r10(s, a, n, 0);
    enc_encode_r10(s, b, n, 1);
    int pack_ok = memcmp(a, b, n * 4) == 0;
    enc_decode_r10(a, da, n, 0);
    enc_decode_r10(a, db, n, 1);
    int unpack_ok = memcmp(da, db, n * 4) == 0;

    int round_ok = 1;
    for (size_t i = 0; i < n; i++)
        for (int c = 0; c < 3; c++)
            if (da[i*4+c] != s[i*4+c]) round_ok = 0;
    for (size_t i = 0; i < n; i++) if (da[i*4+3] != 255) round_ok = 0;

    printf("%-28s n=%7d off=%d %s: pack %s unpack %s roundtrip %s\n", what, count, offset,
           (pack_ok && unpack_ok && round_ok) ? "ok  " : "FAIL",
           pack_ok ? "same" : "DIFF", unpack_ok ? "same" : "DIFF", round_ok ? "exact" : "LOSSY");
    if (!(pack_ok && unpack_ok && round_ok)) failures++;
    free(bgra); free(r10a); free(r10b); free(deca); free(decb);
}

int main(void) {
    srand(12345);
    check("random", 1280 * 720, 0, 0);
    check("random, tail 1", 1280 * 720 + 1, 0, 0);
    check("random, tail 3", 1280 * 720 + 3, 0, 0);
    check("random, tail 2 under", 1280 * 720 - 2, 0, 0);
    check("random, unaligned +1", 1280 * 720, 1, 0);
    check("random, unaligned +5", 1280 * 720 + 3, 5, 0);
    check("edges 0/255/pattern", 1280 * 720, 0, 1);

    const size_t n = 1280u * 720u;
    unsigned char *bgra = malloc(n * 4);
    unsigned *r10 = malloc(n * 4);
    unsigned char *dec = malloc(n * 4);
    for (size_t i = 0; i < n * 4; i++) bgra[i] = (unsigned char)(rand() & 0xFF);
    for (size_t i = 0; i < n; i++) bgra[i*4+3] = 255;

    const int reps = 200;
    double t0 = now_ms();
    for (int r = 0; r < reps; r++) enc_encode_r10(bgra, r10, n, 0);
    double t_scalar = (now_ms() - t0) / reps;
    t0 = now_ms();
    for (int r = 0; r < reps; r++) enc_encode_r10(bgra, r10, n, 1);
    double t_simd = (now_ms() - t0) / reps;
    t0 = now_ms();
    for (int r = 0; r < reps; r++) enc_decode_r10(r10, dec, n, 0);
    double d_scalar = (now_ms() - t0) / reps;
    t0 = now_ms();
    for (int r = 0; r < reps; r++) enc_decode_r10(r10, dec, n, 1);
    double d_simd = (now_ms() - t0) / reps;

    printf("\nencode 1280x720: scalar %.3f ms  simd %.3f ms  speedup %.2fx\n", t_scalar, t_simd, t_scalar / t_simd);
    printf("decode 1280x720: scalar %.3f ms  simd %.3f ms  speedup %.2fx\n", d_scalar, d_simd, d_scalar / d_simd);
    printf("\n%s (%d failing case(s))\n", failures ? "FAILED" : "ALL CASES PASS", failures);
    free(bgra); free(r10); free(dec);
    return failures ? 1 : 0;
}
