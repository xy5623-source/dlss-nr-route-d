/* bridge_gemm -- the same GEMM, through whichever backend the bridge loaded.
 *
 *   bridge_gemm <vulkan|d3d12|both> [M] [N] [K] [iters]
 *
 * Same inputs (a fixed generator, values exact in half), same shape, same call:
 *   gb_shader("gemm_coopmat.spv") -> gb_reserve -> gb_gemm
 * Prints the hash of C, the error against a double-precision CPU reference, and the
 * time per run. "both" runs the two backends one after the other in one process and
 * compares their outputs with each other, which is the number that matters: how far
 * apart two implementations of the same kernel are, and what the toll is.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <windows.h>
#include "gpu_bridge.h"

/* IEEE half, round to nearest even: the inputs must be identical for every backend,
 * so they are built here and not by whatever the backend does internally. */
static unsigned short f2h(float f)
{
	unsigned x; memcpy(&x, &f, 4);
	unsigned sign = (x >> 16) & 0x8000u, e = (x >> 23) & 0xffu, m = x & 0x7fffffu;
	if (e == 0xff) return (unsigned short)(sign | 0x7c00u | (m ? 0x200u : 0));
	int he = (int)e - 127 + 15;
	if (he >= 0x1f) return (unsigned short)(sign | 0x7c00u);
	if (he <= 0) {
		if (he < -10) return (unsigned short)sign;
		m |= 0x800000u;
		unsigned shift = (unsigned)(14 - he);
		unsigned h = m >> shift, rem = m & ((1u << shift) - 1), half = 1u << (shift - 1);
		if (rem > half || (rem == half && (h & 1))) h++;
		return (unsigned short)(sign | h);
	}
	unsigned h = ((unsigned)he << 10) | (m >> 13), rem = m & 0x1fffu;
	if (rem > 0x1000u || (rem == 0x1000u && (h & 1))) h++;
	return (unsigned short)(sign | h);
}

static float h2f(unsigned short h)
{
	unsigned sign = (unsigned)(h & 0x8000u) << 16, e = (h >> 10) & 0x1fu, m = h & 0x3ffu, x;
	if (e == 0) { if (!m) { x = sign; } else { e = 127 - 15 + 1; while (!(m & 0x400u)) { m <<= 1; e--; } m &= 0x3ffu; x = sign | (e << 23) | (m << 13); } }
	else if (e == 0x1f) x = sign | 0x7f800000u | (m << 13);
	else x = sign | ((e + 127 - 15) << 23) | (m << 13);
	float f; memcpy(&f, &x, 4); return f;
}

static unsigned long long fnv(const void *p, size_t n)
{
	const unsigned char *b = p; unsigned long long h = 1469598103934665603ull;
	for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
	return h;
}

typedef struct { int ok; unsigned long long hash; double max_abs, max_rel, rms, cond, ms; float *c; } run_t;

static run_t run(const char *which, unsigned M, unsigned N, unsigned K, unsigned iters,
                 const unsigned short *A, const unsigned short *B)
{
	run_t r; memset(&r, 0, sizeof r);
	int rc = gb_open(which);
	if (rc) { printf("  %-7s open FAIL(%d): %s\n", which, rc, gb_error()); return r; }
	rc = gb_shader("gemm_coopmat.spv");
	if (rc) { printf("  %-7s shader FAIL(%d): %s\n", which, rc, gb_error()); gb_close(); return r; }
	void *pa = NULL, *pb = NULL, *pc = NULL;
	rc = gb_reserve(M, N, K, &pa, &pb, &pc);
	if (rc) { printf("  %-7s reserve FAIL(%d): %s\n", which, rc, gb_error()); gb_close(); return r; }
	memcpy(pa, A, (size_t)M * K * 2);
	memcpy(pb, B, (size_t)K * N * 2);
	rc = gb_gemm(M, N, K, NULL, NULL, NULL, 1);
	if (rc) { printf("  %-7s gemm FAIL(%d): %s\n", which, rc, gb_error()); gb_close(); return r; }
	LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
	rc = gb_gemm(M, N, K, NULL, NULL, NULL, iters);
	QueryPerformanceCounter(&t1);
	if (rc) { printf("  %-7s timed gemm FAIL(%d): %s\n", which, rc, gb_error()); gb_close(); return r; }
	r.ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart / (double)iters;

	r.c = malloc((size_t)M * N * 4);
	memcpy(r.c, pc, (size_t)M * N * 4);
	r.hash = fnv(r.c, (size_t)M * N * 4);

	/* CPU reference in double. max_rel divides by the result, which explodes where the sum
	 * cancels to nothing; rms and cond are the two numbers that survive cancellation. */
	double ss = 0, sr = 0;
	for (unsigned i = 0; i < M; i++)
		for (unsigned j = 0; j < N; j++) {
			double acc = 0, abssum = 0;
			for (unsigned k = 0; k < K; k++) {
				double t = (double)h2f(A[(size_t)i * K + k]) * (double)h2f(B[(size_t)k * N + j]);
				acc += t;
				abssum += t < 0 ? -t : t;
			}
			double d = r.c[(size_t)i * N + j] - acc;
			if (d < 0) d = -d;
			if (d > r.max_abs) r.max_abs = d;
			double den = acc < 0 ? -acc : acc;
			if (den > 1e-9 && d / den > r.max_rel) r.max_rel = d / den;
			ss += d * d;
			sr += acc * acc;
			double cd = d / (abssum > 1e-9 ? abssum : 1.0);
			if (cd > r.cond) r.cond = cd;
		}
	r.rms = sr > 0 ? sqrt(ss / sr) : 0.0;
	r.ok = 1;
	gb_close();
	return r;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc < 2) { fprintf(stderr, "usage: bridge_gemm <vulkan|d3d12|both> [M] [N] [K] [iters]\n"); return 2; }
	unsigned M = argc > 2 ? (unsigned)atoi(argv[2]) : 256;
	unsigned N = argc > 3 ? (unsigned)atoi(argv[3]) : 256;
	unsigned K = argc > 4 ? (unsigned)atoi(argv[4]) : 256;
	unsigned iters = argc > 5 ? (unsigned)atoi(argv[5]) : 20;

	int hard = argc > 6 && strcmp(argv[6], "rand") == 0;
	unsigned long long s = 88172645463325252ull;
	unsigned short *A = malloc((size_t)M * K * 2), *B = malloc((size_t)K * N * 2);
	for (size_t i = 0; i < (size_t)M * K; i++) {
		if (hard) {                       /* arbitrary reals: fp16 rounds them, so the inputs
		                                     carry real mantissas and accumulation order matters */
			s ^= s << 13; s ^= s >> 7; s ^= s << 17;
			A[i] = f2h((float)((double)(s >> 40) / 16777216.0 * 8.0 - 4.0));
		} else {
			int v = (int)((i * 37u) % 511u) - 255;        /* /256: exact in half */
			A[i] = f2h((float)v / 256.0f);
		}
	}
	for (size_t i = 0; i < (size_t)K * N; i++) {
		if (hard) {
			s ^= s << 13; s ^= s >> 7; s ^= s << 17;
			B[i] = f2h((float)((double)(s >> 40) / 16777216.0 * 8.0 - 4.0));
		} else {
			int v = (int)((i * 53u + 11u) % 511u) - 255;
			B[i] = f2h((float)v / 256.0f);
		}
	}

	printf("shape=%ux%ux%u iters=%u inputs=%s\n", M, N, K, iters, hard ? "rand" : "exact");
	run_t a, b; memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
	int both = strcmp(argv[1], "both") == 0;
	if (both || !strcmp(argv[1], "vulkan")) {
		a = run("vulkan", M, N, K, iters, A, B);
		if (a.ok) printf("  vulkan hash=%016llx max_abs=%.3e rms=%.3e cond=%.3e ms=%.3f\n", a.hash, a.max_abs, a.rms, a.cond, a.ms);
	}
	if (both || !strcmp(argv[1], "d3d12")) {
		b = run("d3d12", M, N, K, iters, A, B);
		if (b.ok) printf("  d3d12  hash=%016llx max_abs=%.3e rms=%.3e cond=%.3e ms=%.3f\n", b.hash, b.max_abs, b.rms, b.cond, b.ms);
	}
	if (both && a.ok && b.ok) {
		double md = 0; int mdbits = 0;
		for (size_t i = 0; i < (size_t)M * N; i++) {
			double d = (double)a.c[i] - (double)b.c[i];
			if (d < 0) d = -d;
			if (d > md) md = d;
			unsigned ua, ub; memcpy(&ua, &a.c[i], 4); memcpy(&ub, &b.c[i], 4);
			if (ua != ub) mdbits++;
		}
		printf("  cross: hash_equal=%s max_abs_diff=%.3e differing=%d/%u  vulkan_speedup=%.2fx\n",
		       a.hash == b.hash ? "yes" : "no", md, mdbits, M * N, a.ms > 0 ? b.ms / a.ms : 0.0);
	}
	return (a.ok || b.ok) ? 0 : 1;
}
