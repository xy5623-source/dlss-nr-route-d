/* gpu_bridge.h -- one call surface, either compute backend.
 *
 * libxmx.dll (Vulkan) and libd3dmx.dll (Direct3D 12) already export the same xmx_*
 * names with the same semantics; this layer adds the three things a caller needs to
 * treat them as interchangeable:
 *   1. choose the backend at run time (no relink),
 *   2. a capability report, so a caller can see what THIS backend does differently,
 *   3. a hard contract: a call the backend does not implement fails loudly, and the
 *      probe names the missing entry instead of silently doing nothing.
 * Symbols resolved here are the primitives, not the NR graph: buffer, pipeline,
 * dispatch, barrier, timeline, upload.
 */
#ifndef GPU_BRIDGE_H
#define GPU_BRIDGE_H
#include <stddef.h>

typedef struct {
	char runtime[16];      /* "vulkan" or "d3d12" */
	char device[192];
	int coopmat, portable, coopvec, discrete;
	int preserve16, half_by_cast, half_bits, staged_packed;
	int missing;           /* count of optional contract entries this backend lacks */
	char missing_names[512];
} gb_caps;

enum {
	GB_OK = 0,
	GB_EPATH = -1,      /* unrecognised backend name */
	GB_ELOAD = -2,      /* the library is not there */
	GB_ESYMBOL = -3,    /* a required entry is missing */
	GB_ESTATE = -4,     /* call out of order (no backend open / shader not set) */
	GB_ERUN = -5        /* the backend reported an error: see gb_error() */
};

int            gb_open(const char *which);   /* "vulkan" | "d3d12" | "auto" | a dll path */
int            gb_close(void);
const gb_caps *gb_caps_get(void);
const char    *gb_error(void);
const char    *gb_path(void);
/* where gb_open's time goes: LoadLibrary, then the runtime's own device creation */
double         gb_ms_load(void);
double         gb_ms_device(void);

int gb_shader(const char *name);                                       /* 1. pipeline */
int gb_reserve(unsigned M, unsigned N, unsigned K, void **pa, void **pb, void **pc);
int gb_gemm(unsigned M, unsigned N, unsigned K, void *a, void *b, void *c, unsigned iters); /* 3. dispatch */
int gb_buf_new(unsigned long long bytes);                              /* 2. buffer */
int gb_buf_upload(int id, const void *src, size_t n);                  /* 6. upload */
int gb_buf_download(int id, void *dst, size_t n);
int gb_buf_free(int id);
/* the resident path: passes recorded into one command buffer, the way the frame library
 * drives its graph, instead of one dispatch at a time. Same names on every runtime. */
int gb_res_init(const char *gemm, const char *unary, const char *row,
                const char *history, const char *tiled, const char *staged);
int gb_buf_new_kind(unsigned long long bytes, int kind);   /* kind: 0 graph, 1 host-read, 2 host-write */
int gb_rec_gemm(int a, int b, int c, unsigned M, unsigned N, unsigned K);   /* dense, no batch */
int gb_rec_unary(unsigned kind, int a, int b, int c, int d, unsigned n, unsigned channels, float p0);
int gb_rec_row(unsigned kind, int a, int b, int c, int d, unsigned rows, unsigned width,
               unsigned heads, unsigned stride, float cap);
int gb_rec_copy(int source, int target, unsigned long long bytes);
/* the runtime's own per-pass timestamps: kind = family*32 + subkind,
 * families 0 gemm, 1 tiled, 2 staged, 3 unary, 4 row, 5 history, 6 copy */
int      gb_profile(int on);
void     gb_profile_reset(void);
double   gb_profile_ms(unsigned kind);
unsigned gb_profile_count(unsigned kind);
unsigned gb_profile_each_count(void);
double   gb_profile_each_ms(unsigned i);
unsigned gb_profile_each_kind(unsigned i);
int gb_begin(void);                                                    /* 5. timeline */
int gb_submit(void);
int gb_sync(int on);                                                   /* 4. barrier */
int gb_finish(void);
#endif
