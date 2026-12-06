/* bridge_graph -- a three-pass graph recorded through the bridge, on either backend.
 *
 *   bridge_graph <vulkan|d3d12|both> [M] [N] [K] [iters] [scale]
 *
 *   pass 1  GEMM        C = A(MxK half) * B(KxN half) -> float
 *   pass 2  unary       D = C * p0                      (kind SCALE = 4)
 *   pass 3  row         S = softmax(D) per row          (kind SOFTMAX = 1)
 *
 * Everything is recorded between gb_begin() and gb_submit(), which is how the frame
 * library drives a block; the download at the end is what waits for the queue.
 * Prints the graph time and the error against a double-precision CPU reference of the
 * same three passes; with "both" it also compares the two backends with each other.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <windows.h>
#include "gpu_bridge.h"

enum { KIND_SCALE = 4, KIND_SOFTMAX = 1 };   /* nr_frame.c: SCALE, SOFTMAX */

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
	if (e == 0) { if (!m) x = sign; else { e = 127 - 15 + 1; while (!(m & 0x400u)) { m <<= 1; e--; } m &= 0x3ffu; x = sign | (e << 23) | (m << 13); } }
	else if (e == 0x1f) x = sign | 0x7f800000u | (m << 13);
	else x = sign | ((e + 127 - 15) << 23) | (m << 13);
	float f; memcpy(&f, &x, 4); return f;
}

static double rms_of(const float *got, const double *want, size_t n)
{
	double ss = 0, sr = 0;
	for (size_t i = 0; i < n; i++) {
		double d = (double)got[i] - want[i];
		ss += d * d; sr += want[i] * want[i];
	}
	return sr > 0 ? sqrt(ss / sr) : 0.0;
}

typedef struct { int ok; float *d, *s; double ms, warm_ms, p_gemm, p_unary, p_row;
                 double rms_scale, rms_soft, rowsum0, maxv;
                 double first_ms, med_ms, t_open, t_init, t_res, t_alloc, t_load, t_device, t_reopen; unsigned nstamps; double stamp_ms[16]; unsigned stamp_kind[16]; char shaders[3][32]; } graph_t;

static int record_one(int passes, int a, int b, int c, int d, int s, unsigned M, unsigned N,
                      unsigned K, float p0, const char *which)
{
	if (gb_begin()) { printf("  %-7s begin FAIL: %s\n", which, gb_error()); return -1; }
	/* GB_GRAPH_PASSES is the pass count of the recorded block: 3 (the default) is the
	 * documented gemm -> scale -> softmax; a larger n repeats that chain n/3 times, which is
	 * how a caller measures the per-pass cost of recording at the pass count a real network
	 * has (~200-300) instead of at three. Below 3 it truncates as it always did. */
	int reps = passes < 3 ? 1 : passes / 3;
	int chain = passes < 3 ? passes : 3;
	for (int r = 0; r < reps; r++) {
		if (gb_rec_gemm(a, b, c, M, N, K)) { printf("  %-7s rec_gemm FAIL: %s\n", which, gb_error()); return -2; }
		if (chain >= 2 && gb_rec_unary(KIND_SCALE, c, c, d, c, M * N, 0, p0)) {
			printf("  %-7s rec_unary FAIL: %s\n", which, gb_error()); return -3;
		}
		if (chain >= 3 && gb_rec_row(KIND_SOFTMAX, d, d, s, d, M, N, 0, 0, 0.0f)) {
			printf("  %-7s rec_row FAIL: %s\n", which, gb_error()); return -4;
		}
	}
	if (gb_submit()) { printf("  %-7s submit FAIL: %s\n", which, gb_error()); return -5; }
	return 0;
}

static graph_t run_graph(const char *which, unsigned M, unsigned N, unsigned K, unsigned iters,
                         float p0, const unsigned short *A, const unsigned short *B)
{
	graph_t g; memset(&g, 0, sizeof g);
	LARGE_INTEGER f, p0c, p1c; QueryPerformanceFrequency(&f);
#define PMS(a, b) ((double)((b).QuadPart - (a).QuadPart) * 1000.0 / (double)f.QuadPart)
	QueryPerformanceCounter(&p0c);
	int rc = gb_open(which);
	if (rc) { printf("  %-7s open FAIL(%d): %s\n", which, rc, gb_error()); return g; }
	QueryPerformanceCounter(&p1c); g.t_open = PMS(p0c, p1c);
	g.t_load = gb_ms_load(); g.t_device = gb_ms_device();
	const gb_caps *cap = gb_caps_get();
	/* the portable twins where the device has no matrix units, exactly as nr_frame.c picks */
	snprintf(g.shaders[0], 32, "%s", cap->portable ? "gemm_portable.spv" : "gemm_resident.spv");
	snprintf(g.shaders[1], 32, "%s", "resident.spv");
	snprintf(g.shaders[2], 32, "%s", "attention.spv");
	/* the resident runtime stands on the plain one: xmx_init() loads the module table the
	 * resident passes are built from (nr_frame.c does the same two calls in this order) */
	const char *plain = cap->portable ? "gemm_portable_desc.spv" : "gemm_coopmat.spv";
	QueryPerformanceCounter(&p0c);
	rc = gb_shader(plain);
	QueryPerformanceCounter(&p1c); g.t_init = PMS(p0c, p1c);
	if (rc) { printf("  %-7s init(%s) FAIL(%d): %s\n", which, plain, rc, gb_error()); gb_close(); return g; }
	QueryPerformanceCounter(&p0c);
	rc = gb_res_init(g.shaders[0], g.shaders[1], g.shaders[2], "history.spv",
	                 cap->portable ? "gemm_portable_tiled.spv" : "gemm_tiled.spv",
	                 cap->portable ? "gemm_portable.spv" : "gemm_staged.spv");
	QueryPerformanceCounter(&p1c); g.t_res = PMS(p0c, p1c);
	if (rc) { printf("  %-7s res_init FAIL(%d): %s (%s,%s,%s)\n", which, rc, gb_error(),
	                 g.shaders[0], g.shaders[1], g.shaders[2]); gb_close(); return g; }

	int a = gb_buf_new((unsigned long long)M * K * 2);
	int b = gb_buf_new((unsigned long long)K * N * 2);
	int c = gb_buf_new((unsigned long long)M * N * 4);
	int d = gb_buf_new((unsigned long long)M * N * 4);
	int s = gb_buf_new((unsigned long long)M * N * 4);
	if (a < 0 || b < 0 || c < 0 || d < 0 || s < 0) {
		printf("  %-7s buffer FAIL: %s\n", which, gb_error()); gb_close(); return g;
	}
	if (gb_buf_upload(a, A, (size_t)M * K * 2) || gb_buf_upload(b, B, (size_t)K * N * 2)) {
		printf("  %-7s upload FAIL: %s\n", which, gb_error()); gb_close(); return g;
	}

	int passes = getenv("GB_GRAPH_PASSES") ? atoi(getenv("GB_GRAPH_PASSES")) : 3;
	g.d = malloc((size_t)M * N * 4);
	g.s = malloc((size_t)M * N * 4);
	LARGE_INTEGER t0, t1;
#define ELAPSED_MS(a, b) PMS(a, b)
	/* One untimed graph first, and the download that waits for it: the first submission on
	 * Vulkan pays a one-off warm-up (driver compilation of the resident pipelines). Timing
	 * it inside the loop, as the first version did, reports ~36 ms/iters and makes the
	 * per-graph cost look like 0.83 ms when it is not. bridge_gemm already warms up, so
	 * comparing a cold graph against its warm single dispatch was not like for like. */
	QueryPerformanceCounter(&t0);
	if (record_one(passes, a, b, c, d, s, M, N, K, p0, which)) { gb_close(); return g; }
	if (gb_buf_download(d, g.d, (size_t)M * N * 4)) { printf("  %-7s download FAIL: %s\n", which, gb_error()); gb_close(); return g; }
	QueryPerformanceCounter(&t1);
	g.warm_ms = ELAPSED_MS(t0, t1);

	int warmth = getenv("GB_GRAPH_WARM") ? atoi(getenv("GB_GRAPH_WARM")) : 1;
	for (int w = 1; w < warmth; w++)
		if (record_one(passes, a, b, c, d, s, M, N, K, p0, which)) { gb_close(); return g; }
	if (getenv("GB_GRAPH_PROF") ? atoi(getenv("GB_GRAPH_PROF")) : 1) gb_profile(1);
	gb_profile_reset();
	double *each = calloc(iters > 0 ? iters : 1, sizeof(double));
	QueryPerformanceCounter(&t0);
	for (unsigned it = 0; it < iters; it++) {
		LARGE_INTEGER i0, i1;
		QueryPerformanceCounter(&i0);
		if (record_one(passes, a, b, c, d, s, M, N, K, p0, which)) { gb_close(); return g; }
		QueryPerformanceCounter(&i1);
		each[it] = ELAPSED_MS(i0, i1);
	}
	if (gb_buf_download(d, g.d, (size_t)M * N * 4) || gb_buf_download(s, g.s, (size_t)M * N * 4)) {
		printf("  %-7s download FAIL: %s\n", which, gb_error()); gb_close(); return g;
	}
	QueryPerformanceCounter(&t1);
	g.ms = ELAPSED_MS(t0, t1) / (double)iters;
	/* median of the per-graph times: the mean is useless while a one-time compile hides in it */
	{
		double *sorted = malloc((iters > 0 ? iters : 1) * sizeof(double));
		memcpy(sorted, each, (iters > 0 ? iters : 1) * sizeof(double));
		for (unsigned i = 0; i < iters; i++)
			for (unsigned j = i + 1; j < iters; j++)
				if (sorted[j] < sorted[i]) { double t = sorted[i]; sorted[i] = sorted[j]; sorted[j] = t; }
		g.first_ms = iters ? each[0] : 0.0;
		g.med_ms = iters ? sorted[iters / 2] : 0.0;
		free(sorted);
		free(each);
	}
	/* the runtime's own per-pass stamps, divided the same way: family 0 gemm, 3 unary, 4 row */
	g.nstamps = gb_profile_each_count();
	if (g.nstamps > 16) g.nstamps = 16;
	for (unsigned i = 0; i < g.nstamps; i++) {
		g.stamp_ms[i] = gb_profile_each_ms(i);
		g.stamp_kind[i] = gb_profile_each_kind(i);
	}
	/* per graph, averaged over the stamps the ring kept: profile_ms() sums the whole ring, so
	 * dividing that by iters gives 0.000 once the ring is shorter than the run (first cut did
	 * exactly that and printed three zeros). */
	{
		unsigned ng = 0, nu = 0, nr = 0; double sg = 0, su = 0, sr = 0;
		for (unsigned i = 0; i < g.nstamps; i++) {
			unsigned fam = g.stamp_kind[i] / 32;
			if (fam == 3) { su += g.stamp_ms[i]; nu++; }
			else if (fam == 4) { sr += g.stamp_ms[i]; nr++; }
			else { sg += g.stamp_ms[i]; ng++; }
		}
		g.p_gemm = ng ? sg / ng : 0.0;
		g.p_unary = nu ? su / nu : 0.0;
		g.p_row = nr ? sr / nr : 0.0;
	}
#undef ELAPSED_MS
	/* close and open again: the cost of a device is either per process or per open, and
	 * only a second open in the same process tells them apart */
	{
		LARGE_INTEGER q0, q1;
		QueryPerformanceCounter(&q0);
		gb_close();
		int r2 = gb_open(which);
		QueryPerformanceCounter(&q1);
		g.t_reopen = r2 ? -1.0 : PMS(q0, q1);
		gb_close();
	}

	/* CPU reference of the same three passes, in double */
	double *ref = malloc((size_t)M * N * sizeof(double));
	double *soft = malloc((size_t)M * N * sizeof(double));
	for (unsigned i = 0; i < M; i++)
		for (unsigned j = 0; j < N; j++) {
			double acc = 0;
			for (unsigned k = 0; k < K; k++)
				acc += (double)h2f(A[(size_t)i * K + k]) * (double)h2f(B[(size_t)k * N + j]);
			ref[(size_t)i * N + j] = acc * (double)p0;
		}
	for (unsigned i = 0; i < M; i++) {
		double sum = 0;
		for (unsigned j = 0; j < N; j++) { double e = exp(ref[(size_t)i * N + j]); soft[(size_t)i * N + j] = e; sum += e; }
		for (unsigned j = 0; j < N; j++) soft[(size_t)i * N + j] /= sum;
	}
	/* a row of a softmax sums to 1 if the kernel is a softmax at all; the reference is
	 * plain exp/sum in double, while the kernel is the vendor's f16 softmax (no max
	 * subtraction, hard clamps), so rms_soft is a shape check, not a pass/fail */
	g.rowsum0 = 0;
	for (unsigned j = 0; j < N; j++) g.rowsum0 += g.s[j];
	g.maxv = 0;
	for (size_t i = 0; i < (size_t)M * N; i++) if (g.s[i] > g.maxv) g.maxv = g.s[i];
	g.rms_scale = rms_of(g.d, ref, (size_t)M * N);
	g.rms_soft = rms_of(g.s, soft, (size_t)M * N);
	free(ref); free(soft);
	g.ok = 1;
	return g;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc < 2) { fprintf(stderr, "usage: bridge_graph <vulkan|d3d12|both> [M] [N] [K] [iters] [scale]\n"); return 2; }
	unsigned M = argc > 2 ? (unsigned)atoi(argv[2]) : 256;
	unsigned N = argc > 3 ? (unsigned)atoi(argv[3]) : 512;
	unsigned K = argc > 4 ? (unsigned)atoi(argv[4]) : 256;
	unsigned iters = argc > 5 ? (unsigned)atoi(argv[5]) : 5;
	float p0 = argc > 6 ? (float)atof(argv[6]) : 1.5f;

	unsigned short *A = malloc((size_t)M * K * 2), *B = malloc((size_t)K * N * 2);
	unsigned long long st = 88172645463325252ull;
	for (size_t i = 0; i < (size_t)M * K; i++) { st ^= st << 13; st ^= st >> 7; st ^= st << 17; A[i] = f2h((float)((double)(st >> 40) / 16777216.0 * 4.0 - 2.0)); }
	for (size_t i = 0; i < (size_t)K * N; i++) { st ^= st << 13; st ^= st >> 7; st ^= st << 17; B[i] = f2h((float)((double)(st >> 40) / 16777216.0 * 4.0 - 2.0)); }

	printf("graph=gemm(%ux%ux%u) -> scale(%.3f) -> softmax(rows=%u width=%u) iters=%u\n", M, N, K, p0, M, N, iters);
	graph_t a, b; memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
	int both = strcmp(argv[1], "both") == 0;
	if (both || !strcmp(argv[1], "vulkan")) {
		a = run_graph("vulkan", M, N, K, iters, p0, A, B);
		if (a.ok) { printf("  vulkan first=%.2f median=%.3f warm=%.2f rms_scale=%.2e rowsum=%.6f [%s]\n",
				          a.first_ms, a.med_ms, a.warm_ms, a.rms_scale, a.rowsum0, a.shaders[0]);
			printf("      vk phases load=%.2f device=%.2f (open=%.2f) init=%.2f res_init=%.2f warm=%.2f reopen=%.2f / graph gemm=%.3f unary=%.3f row=%.3f\n", a.t_load, a.t_device, a.t_open, a.t_init, a.t_res, a.warm_ms, a.t_reopen, a.p_gemm, a.p_unary, a.p_row);
			for (unsigned i = 0; i < a.nstamps; i++) printf("      vk stamp[%u] kind=%u %.3f ms\n", i, a.stamp_kind[i], a.stamp_ms[i]); }
	}
	if (both || !strcmp(argv[1], "d3d12")) {
		b = run_graph("d3d12", M, N, K, iters, p0, A, B);
		if (b.ok) { printf("  d3d12  first=%.2f median=%.3f warm=%.2f rms_scale=%.2e rowsum=%.6f [%s]\n",
				          b.first_ms, b.med_ms, b.warm_ms, b.rms_scale, b.rowsum0, b.shaders[0]);
			printf("      d3d phases load=%.2f device=%.2f (open=%.2f) init=%.2f res_init=%.2f warm=%.2f reopen=%.2f / graph gemm=%.3f unary=%.3f row=%.3f\n", b.t_load, b.t_device, b.t_open, b.t_init, b.t_res, b.warm_ms, b.t_reopen, b.p_gemm, b.p_unary, b.p_row);
			for (unsigned i = 0; i < b.nstamps; i++) printf("      d3d stamp[%u] kind=%u %.3f ms\n", i, b.stamp_kind[i], b.stamp_ms[i]); }
	}
	if (both && a.ok && b.ok) {
		double md = 0, ss = 0, sr = 0; int nd = 0;
		for (size_t i = 0; i < (size_t)M * N; i++) {
			double x = (double)a.s[i] - (double)b.s[i];
			if (x < 0) x = -x;
			if (x > md) md = x;
			ss += x * x; sr += (double)a.s[i] * a.s[i];
			unsigned ua, ub; memcpy(&ua, &a.s[i], 4); memcpy(&ub, &b.s[i], 4);
			if (ua != ub) nd++;
		}
		printf("  cross softmax: max_abs=%.3e rms=%.3e differing=%d/%u  vulkan_speedup=%.2fx\n",
		       md, sr > 0 ? sqrt(ss / sr) : 0.0, nd, M * N, a.ms > 0 ? b.ms / a.ms : 0.0);
	}
	return (a.ok || b.ok) ? 0 : 1;
}
