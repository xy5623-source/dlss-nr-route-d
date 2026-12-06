// encode.h -- the two per-pixel conversions on the backbuffer path, scalar and SSE2.
//
// The game runs a R10G10B10A2 swapchain (fmt=24 in the hook log), so both directions go
// through these loops every frame: 921k pixels of shift/mask each way. The SSE2 versions
// were added because that was the last measurable CPU cost after the copies were removed
// (LOG 28). Kept in a header so tools/enc_test.c can check them against the scalar ones.
#ifndef NR_ENCODE_H
#define NR_ENCODE_H
#include <stddef.h>

#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#define ENC_HAVE_SSE2 1
#else
#define ENC_HAVE_SSE2 0
#endif

/* R10G10B10A2 (packed 32-bit) -> 8-bit BGRA. The 10-bit fields lose their two low bits. */
static void enc_decode_r10(const unsigned *src, unsigned char *dst, size_t n, int simd) {
    size_t i = 0;
#if ENC_HAVE_SSE2
    if (simd) {
        const __m128i mask = _mm_set1_epi32(1023);
        const __m128i alpha = _mm_set1_epi32((int)0xFF000000u);
        for (; i + 4 <= n; i += 4) {
            __m128i v = _mm_loadu_si128((const __m128i *)(src + i));
            /* byte order is B,G,R,A: the blue field (bits 20..29) lands in byte 0,
             * green in byte 1, red (bits 0..9) in byte 2 */
            __m128i b = _mm_srli_epi32(_mm_and_si128(_mm_srli_epi32(v, 20), mask), 2);
            __m128i g = _mm_slli_epi32(_mm_srli_epi32(_mm_and_si128(_mm_srli_epi32(v, 10), mask), 2), 8);
            __m128i r = _mm_slli_epi32(_mm_srli_epi32(_mm_and_si128(v, mask), 2), 16);
            __m128i px = _mm_or_si128(_mm_or_si128(r, g), _mm_or_si128(b, alpha));
            _mm_storeu_si128((__m128i *)(dst + i * 4), px);
        }
    }
#endif
    (void)simd;
    for (; i < n; i++) {
        unsigned v = src[i];
        dst[i*4+0] = (unsigned char)(((v >> 20) & 1023) >> 2);
        dst[i*4+1] = (unsigned char)(((v >> 10) & 1023) >> 2);
        dst[i*4+2] = (unsigned char)((v & 1023) >> 2);
        dst[i*4+3] = 255;
    }
}

/* 8-bit BGRA -> R10G10B10A2. Fields sit at bit 0 (r), 10 (g), 20 (b), 30 (alpha = 3). */
static void enc_encode_r10(const unsigned char *src, unsigned *dst, size_t n, int simd) {
    size_t i = 0;
#if ENC_HAVE_SSE2
    if (simd) {
        const __m128i byte = _mm_set1_epi32(0xFF);
        const __m128i alpha = _mm_set1_epi32((int)0xC0000000u);
        for (; i + 4 <= n; i += 4) {
            __m128i px = _mm_loadu_si128((const __m128i *)(src + i * 4));
            __m128i b = _mm_slli_epi32(_mm_and_si128(px, byte), 22);
            __m128i g = _mm_slli_epi32(_mm_and_si128(_mm_srli_epi32(px, 8), byte), 12);
            __m128i r = _mm_slli_epi32(_mm_and_si128(_mm_srli_epi32(px, 16), byte), 2);
            __m128i out = _mm_or_si128(_mm_or_si128(r, g), _mm_or_si128(b, alpha));
            _mm_storeu_si128((__m128i *)(dst + i), out);
        }
    }
#endif
    (void)simd;
    for (; i < n; i++) {
        unsigned b = src[i*4+0], g = src[i*4+1], r = src[i*4+2];
        dst[i] = ((r << 2) & 1023u) | (((g << 2) & 1023u) << 10) |
                 (((b << 2) & 1023u) << 20) | (3u << 30);
    }
}

#endif
