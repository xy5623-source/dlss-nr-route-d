/* gpu_bridge.c -- load one compute backend at run time and call it by name. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "gpu_bridge.h"

#define OPT(field, name) 	do { g_->field = (void *)GetProcAddress(g_->lib, name); 	     if (!g_->field) record_missing(name); } while (0)

typedef struct {
	HMODULE lib;
	char path[MAX_PATH];
	const char *runtime;
	int (*open)(void);
	int (*close)(void);
	const char *(*error)(void);
	const char *(*device)(void);
	int (*init)(const char *);
	int (*reserve)(unsigned, unsigned, unsigned, void **, void **, void **);
	int (*gemm)(unsigned, unsigned, unsigned, const void *, const void *, void *, unsigned);
	int (*coopmat)(void), (*portable)(void), (*coopvec)(void), (*discrete)(void);
	int (*preserve16)(void), (*half_by_cast)(void), (*half_bits)(void), (*staged_packed)(void);
	int (*buf_create)(unsigned long long);
	int (*buf_upload)(int, const void *, unsigned long long, unsigned long long);
	int (*buf_download)(int, void *, unsigned long long, unsigned long long);
	int (*buf_destroy)(int);
	int (*begin)(void), (*submit)(void), (*sync)(int), (*wait_idle)(void);
	int (*res_init)(const char *, const char *, const char *, const char *, const char *, const char *);
	int (*buf_create_kind)(unsigned long long, int);
	int (*rec_gemm)(int, int, int, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned,
	                unsigned, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned);
	int (*rec_unary)(unsigned, int, int, int, int, unsigned, unsigned, float, unsigned, unsigned,
	                 unsigned, unsigned, unsigned);
	int (*rec_row)(unsigned, int, int, int, int, unsigned, unsigned, unsigned, unsigned, unsigned, float);
	int (*rec_copy)(int, int, unsigned long long, unsigned long long, unsigned long long);
	int (*profile)(int);
	void (*profile_reset)(void);
	double (*profile_ms)(unsigned);
	unsigned (*profile_count)(unsigned);
	unsigned (*profile_each_count)(void);
	double (*profile_each_ms)(unsigned);
	unsigned (*profile_each_kind)(unsigned);
} gb_lib;

static gb_lib L, *g_ = &L;
static gb_caps C;
static double t_load, t_dev;
static double now_ms(void)
{
	LARGE_INTEGER f, c; static LARGE_INTEGER freq;
	if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
	QueryPerformanceCounter(&c);
	f = freq;
	return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}
double gb_ms_load(void) { return t_load; }
double gb_ms_device(void) { return t_dev; }
static char err[512];
static int opened, have_shader;

static void record_missing(const char *name)
{
	size_t n = strlen(C.missing_names);
	if (C.missing) strncat_s(C.missing_names, sizeof C.missing_names, ",", 1);
	if (n + strlen(name) + 2 < sizeof C.missing_names)
		strncat_s(C.missing_names, sizeof C.missing_names, name, _TRUNCATE);
	C.missing++;
}

static void seterr(const char *what)
{
	snprintf(err, sizeof err, "%s", what);
}

const char *gb_error(void)
{
	if (opened && g_->error) {
		const char *e = g_->error();
		if (e && *e) return e;
	}
	return err;
}

const char *gb_path(void) { return opened ? g_->path : ""; }
const gb_caps *gb_caps_get(void) { return &C; }

/* Where the two backends live. An explicit env var wins, then the layout of this tree
 * (this exe sits in tools\gpu_bridge, the builds in build-vk and build-d3d12 beside it),
 * then whatever the DLL search path already has. */
static int candidates(const char *which, char out[][MAX_PATH], int max)
{
	int n = 0;
	char base[MAX_PATH], tmp[MAX_PATH];
	GetModuleFileNameA(NULL, base, MAX_PATH);
	for (char *p = base + strlen(base); p > base; p--)
		if (*p == '\\' || *p == '/') { *p = 0; break; }
	int vulkan = strcmp(which, "vulkan") == 0;
	const char *envn = vulkan ? "GB_VULKAN_DLL" : "GB_D3D12_DLL";
	const char *e = getenv(envn);
	if (e && *e && n < max) snprintf(out[n++], MAX_PATH, "%s", e);
	const char *rel = vulkan ? "..\\..\\build-vk\\libxmx.dll" : "..\\..\\build-d3d12\\libd3dmx.dll";
	if (n < max) { snprintf(tmp, sizeof tmp, "%s\\%s", base, rel); snprintf(out[n++], MAX_PATH, "%s", tmp); }
	if (n < max) snprintf(out[n++], MAX_PATH, "%s", vulkan ? "libxmx.dll" : "libd3dmx.dll");
	return n;
}

static int load_one(const char *name)
{
	char cand[4][MAX_PATH];
	int n = candidates(name, cand, 4);
	for (int i = 0; i < n; i++) {
		double t0 = now_ms();
		HMODULE h = LoadLibraryA(cand[i]);
		if (h) t_load = now_ms() - t0;
		if (h) {
			g_->lib = h;
			snprintf(g_->path, sizeof g_->path, "%s", cand[i]);
			g_->runtime = strcmp(name, "vulkan") == 0 ? "vulkan" : "d3d12";
			return GB_OK;
		}
	}
	snprintf(err, sizeof err, "cannot load %s (tried: %s)", name, cand[0]);
	return GB_ELOAD;
}

static int bind_entries(void)
{
	C.missing = 0;
	C.missing_names[0] = 0;
	g_->open = (void *)GetProcAddress(g_->lib, "xmx_open");
	g_->close = (void *)GetProcAddress(g_->lib, "xmx_close");
	g_->error = (void *)GetProcAddress(g_->lib, "xmx_error");
	g_->device = (void *)GetProcAddress(g_->lib, "xmx_device");
	g_->init = (void *)GetProcAddress(g_->lib, "xmx_init");
	g_->reserve = (void *)GetProcAddress(g_->lib, "xmx_reserve");
	g_->gemm = (void *)GetProcAddress(g_->lib, "xmx_gemm");
	if (!g_->open || !g_->close || !g_->error || !g_->device || !g_->init ||
	    !g_->reserve || !g_->gemm) {
		snprintf(err, sizeof err, "%s does not export the required entry points", g_->path);
		return GB_ESYMBOL;
	}
	OPT(coopmat, "xmx_coopmat");     OPT(portable, "xmx_portable");
	OPT(coopvec, "xmx_coopvec");     OPT(discrete, "xmx_discrete");
	OPT(preserve16, "xmx_preserve16"); OPT(half_by_cast, "xmx_half_by_cast");
	OPT(half_bits, "xmx_half_bits"); OPT(staged_packed, "xmx_staged_packed");
	OPT(buf_create, "xmx_buf_create"); OPT(buf_upload, "xmx_buf_upload");
	OPT(buf_download, "xmx_buf_download"); OPT(buf_destroy, "xmx_buf_destroy");
	OPT(begin, "xmx_begin"); OPT(submit, "xmx_submit"); OPT(sync, "xmx_sync");
	OPT(wait_idle, "xmx_wait_idle");
	OPT(res_init, "xmx_res_init"); OPT(buf_create_kind, "xmx_buf_create_kind");
	OPT(rec_gemm, "xmx_rec_gemm"); OPT(rec_unary, "xmx_rec_unary");
	OPT(rec_row, "xmx_rec_row"); OPT(rec_copy, "xmx_rec_copy");
	OPT(profile, "xmx_profile"); OPT(profile_reset, "xmx_profile_reset");
	OPT(profile_ms, "xmx_profile_ms"); OPT(profile_count, "xmx_profile_count");
	OPT(profile_each_count, "xmx_profile_each_count"); OPT(profile_each_ms, "xmx_profile_each_ms");
	OPT(profile_each_kind, "xmx_profile_each_kind");
	return GB_OK;
}

int gb_open(const char *which)
{
	if (opened) gb_close();
	memset(&C, 0, sizeof C);
	memset(g_, 0, sizeof *g_);
	if (!which || !*which || !strcmp(which, "auto")) {
		int ok = load_one("vulkan") == GB_OK && bind_entries() == GB_OK;
		if (!ok && g_->lib) { FreeLibrary(g_->lib); memset(g_, 0, sizeof *g_); }  /* don't leak the loser */
		if (!ok) ok = load_one("d3d12") == GB_OK && bind_entries() == GB_OK;
		if (!ok) return GB_ELOAD;
	} else if (!strcmp(which, "vulkan") || !strcmp(which, "d3d12")) {
		int rc = load_one(which);
		if (rc) return rc;
		rc = bind_entries();
		if (rc) return rc;
	} else {
		HMODULE h = LoadLibraryA(which);
		if (!h) { snprintf(err, sizeof err, "cannot load %s", which); return GB_ELOAD; }
		g_->lib = h;
		snprintf(g_->path, sizeof g_->path, "%s", which);
		g_->runtime = "custom";
		if (bind_entries()) return GB_ESYMBOL;
	}
	opened = 1;
	double d0 = now_ms();
	int orc = g_->open();
	t_dev = now_ms() - d0;
	if (orc) { opened = 0; return GB_ERUN; }
	snprintf(C.runtime, sizeof C.runtime, "%s", g_->runtime);
	snprintf(C.device, sizeof C.device, "%s", g_->device ? g_->device() : "?");
	C.coopmat = g_->coopmat ? g_->coopmat() : -1;
	C.portable = g_->portable ? g_->portable() : -1;
	C.coopvec = g_->coopvec ? g_->coopvec() : -1;
	C.discrete = g_->discrete ? g_->discrete() : -1;
	C.preserve16 = g_->preserve16 ? g_->preserve16() : -1;
	C.half_by_cast = g_->half_by_cast ? g_->half_by_cast() : -1;
	C.half_bits = g_->half_bits ? g_->half_bits() : -1;
	C.staged_packed = g_->staged_packed ? g_->staged_packed() : -1;
	return GB_OK;
}

int gb_close(void)
{
	if (!opened) return GB_OK;
	if (g_->close) g_->close();
	if (g_->lib) FreeLibrary(g_->lib);
	memset(g_, 0, sizeof *g_);
	opened = 0;
	have_shader = 0;
	return GB_OK;
}

int gb_shader(const char *name)
{
	if (!opened) { seterr("gb_shader: no backend open"); return GB_ESTATE; }
	if (g_->init(name)) return GB_ERUN;
	have_shader = 1;
	return GB_OK;
}

int gb_reserve(unsigned M, unsigned N, unsigned K, void **pa, void **pb, void **pc)
{
	if (!opened) { seterr("gb_reserve: no backend open"); return GB_ESTATE; }
	return g_->reserve(M, N, K, pa, pb, pc) ? GB_ERUN : GB_OK;
}

int gb_gemm(unsigned M, unsigned N, unsigned K, void *a, void *b, void *c, unsigned iters)
{
	if (!opened || !have_shader) { seterr("gb_gemm: call gb_shader() first"); return GB_ESTATE; }
	return g_->gemm(M, N, K, a, b, c, iters) ? GB_ERUN : GB_OK;
}

int gb_buf_new(unsigned long long bytes)
{
	if (!opened || !g_->buf_create) { seterr("gb_buf_new: not in this backend's contract"); return GB_ESYMBOL; }
	int id = g_->buf_create(bytes);
	if (id < 0) return GB_ERUN;
	return id;
}
int gb_buf_upload(int id, const void *src, size_t n)
{
	if (!g_->buf_upload) { seterr("gb_buf_upload: not in this backend's contract"); return GB_ESYMBOL; }
	return g_->buf_upload(id, src, 0, n) ? GB_ERUN : GB_OK;
}
int gb_buf_download(int id, void *dst, size_t n)
{
	if (!g_->buf_download) { seterr("gb_buf_download: not in this backend's contract"); return GB_ESYMBOL; }
	return g_->buf_download(id, dst, 0, n) ? GB_ERUN : GB_OK;
}
int gb_buf_free(int id)
{
	if (!g_->buf_destroy) { seterr("gb_buf_free: not in this backend's contract"); return GB_ESYMBOL; }
	return g_->buf_destroy(id) ? GB_ERUN : GB_OK;
}
int gb_begin(void)
{
	if (!g_->begin) { seterr("gb_begin: not in this backend's contract"); return GB_ESYMBOL; }
	return g_->begin() ? GB_ERUN : GB_OK;
}
int gb_submit(void)
{
	if (!g_->submit) { seterr("gb_submit: not in this backend's contract"); return GB_ESYMBOL; }
	/* xmx_submit returns the pass count on success, a negative value on failure */
	return g_->submit() < 0 ? GB_ERUN : GB_OK;
}
int gb_sync(int on)
{
	if (!g_->sync) { seterr("gb_sync: not in this backend's contract"); return GB_ESYMBOL; }
	return g_->sync(on) ? GB_ERUN : GB_OK;
}
int gb_res_init(const char *gemm, const char *unary, const char *row,
                const char *history, const char *tiled, const char *staged)
{
	if (!opened) { seterr("gb_res_init: no backend open"); return GB_ESTATE; }
	if (!g_->res_init) { seterr("gb_res_init: not in this backend's contract"); return GB_ESYMBOL; }
	return g_->res_init(gemm, unary, row, history, tiled, staged) ? GB_ERUN : GB_OK;
}

int gb_buf_new_kind(unsigned long long bytes, int kind)
{
	if (!opened || !g_->buf_create_kind) { seterr("gb_buf_new_kind: not in this backend's contract"); return GB_ESYMBOL; }
	int id = g_->buf_create_kind(bytes, kind);
	return id < 0 ? GB_ERUN : id;
}

int gb_rec_gemm(int a, int b, int c, unsigned M, unsigned N, unsigned K)
{
	if (!g_->rec_gemm) { seterr("gb_rec_gemm: not in this backend's contract"); return GB_ESYMBOL; }
	return g_->rec_gemm(a, b, c, M, N, K, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0) ? GB_ERUN : GB_OK;
}

int gb_rec_unary(unsigned kind, int a, int b, int c, int d, unsigned n, unsigned channels, float p0)
{
	if (!g_->rec_unary) { seterr("gb_rec_unary: not in this backend's contract"); return GB_ESYMBOL; }
	return g_->rec_unary(kind, a, b, c, d, n, channels, p0, 0, 0, 0, 0, 0) ? GB_ERUN : GB_OK;
}

int gb_rec_row(unsigned kind, int a, int b, int c, int d, unsigned rows, unsigned width,
               unsigned heads, unsigned stride, float cap)
{
	if (!g_->rec_row) { seterr("gb_rec_row: not in this backend's contract"); return GB_ESYMBOL; }
	return g_->rec_row(kind, a, b, c, d, rows, width, heads, 0, stride, cap) ? GB_ERUN : GB_OK;
}

int gb_rec_copy(int source, int target, unsigned long long bytes)
{
	if (!g_->rec_copy) { seterr("gb_rec_copy: not in this backend's contract"); return GB_ESYMBOL; }
	return g_->rec_copy(source, target, bytes, 0, 0) ? GB_ERUN : GB_OK;
}

int gb_profile(int on)
{
	if (!g_->profile) { seterr("gb_profile: not in this backend's contract"); return GB_ESYMBOL; }
	return g_->profile(on) ? GB_ERUN : GB_OK;
}
void gb_profile_reset(void) { if (g_->profile_reset) g_->profile_reset(); }
double gb_profile_ms(unsigned kind) { return g_->profile_ms ? g_->profile_ms(kind) : 0.0; }
unsigned gb_profile_count(unsigned kind) { return g_->profile_count ? g_->profile_count(kind) : 0; }
unsigned gb_profile_each_count(void) { return g_->profile_each_count ? g_->profile_each_count() : 0; }
double gb_profile_each_ms(unsigned i) { return g_->profile_each_ms ? g_->profile_each_ms(i) : 0.0; }
unsigned gb_profile_each_kind(unsigned i) { return g_->profile_each_kind ? g_->profile_each_kind(i) : 0; }

int gb_finish(void)
{
	if (!g_->wait_idle) { seterr("gb_finish: not in this backend's contract"); return GB_ESYMBOL; }
	return g_->wait_idle() ? GB_ERUN : GB_OK;
}
