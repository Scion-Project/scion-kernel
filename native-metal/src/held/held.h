/* SPDX-License-Identifier: MIT */
/* Textures whose memory no GPU here samples as it is (extended range, two-plane YCbCr): held in a copy of the driver's own. */
#ifndef NM_HELD_H
#define NM_HELD_H

#include "texture/texture.h"
#include "pipeline/pipeline.h"
#include "held/conv.h"
#include "held/ycbcr.h"

struct mmd_pass;
struct mo_conv_tex;

/* An extended-range texture over a buffer (N11) that a pass reads (its shadow is filled from the buffer before the pass)
 * or writes (the buffer is filled from its shadow after it). The pass holds a reference to the texture. */
struct mmd_xr_use {
   NmbTexture *t;
   bool load, store;
   bool discard; /* a colour attachment not stored: the GPU leaves the shadow other than the buffer */
};

/* ---- extended-range textures over a buffer (N11) ------------------------------------------------------------------
 *
 * An IOSurface (or a buffer) of an extended-range format -- BGR10_XR (554, 'w30r': 32 bits, blue in bits 0-9, green
 * 10-19, red 20-29, 30-31 zero) or BGRA10_XR (552, 64 bits: blue, green, red, alpha in 16-bit chunks, each its 10 bits
 * in bits 6-15) -- keeps its packed memory: other processes read and write it. No Mali-G72 format reads it, so the
 * texture is held (mo_held_format) in a shadow, RGBA16Float in the driver's own memory, and the GPU only ever sees the
 * shadow. The completion thread converts on the CPU at pass boundaries:
 *  - before a pass that reads the texture (samples it, or loads it as a colour attachment), the buffer's rows into the
 *    shadow -- only the rows that differ from the mirror, a copy of the packed bytes as last converted, so an
 *    unchanged surface costs a compare and no conversion;
 *  - after a pass that writes it (stores it as a colour attachment, or a kernel's writable texture), the shadow into
 *    the buffer, and the mirror with it.
 * An XR code x is the value (x - 384) / 510 (Metal's MTLPixelFormat documentation): 384 is 0.0, 894 is 1.0, the rest
 * of 0..1023 the extended range [-0.75294, 1.25294]. Writing rounds to the nearest code and clamps to 0..1023; alpha
 * (BGRA10_XR) is clamped to [0, 1] both ways, as Metal clamps it; BGR10_XR reads alpha 1. The _sRGB variants (553, 555)
 * hold sRGB-encoded codes: the shadow holds linear values, through the sRGB curve extended to negative values by
 * symmetry. Every code survives a round trip through RGBA16Float exactly (a half's error is below half a code).
 * The two-plane RGB10A8_2P_XR10 family (550, 551; N12) is plane 0 of a two-plane IOSurface of CoreVideo's
 * kCVPixelFormatType_30RGBLE_8A_BiPlanar ('b3a8'): plane 0 the colour words of BGR10_XR (blue bits 0-9, green 10-19,
 * red 20-29, 30-31 zero), plane 1 one 8-bit alpha byte a pixel (unorm: byte / 255), each plane at its own offset and
 * rows (the frontend's NmbSurfacePlane: offset and bytes_per_row for plane 0, chroma_offset and chroma_bytes_per_row
 * for plane 1). It is held in the same shadow; a load reads both planes into it, a store writes both back, alpha as
 * round(a * 255) of a clamped to [0, 1]. Over a buffer, over another plane or OSType it is refused by name. */

struct mo_xr {
   pthread_mutex_t lock;
   NmbBuffer *buffer; /* the packed memory: the frontend's buffer over the surface's pages (held until the texture goes) */
   uint8_t *cpu;            /* its first row in the buffer's mapping */
   uint64_t gpu, pitch;     /* its GPU address (the import's cache maintenance) and bytes a row */
   uint32_t bpp;            /* 4 (BGR10_XR, and the colour plane of RGB10A8_2P_XR10) or 8 (BGRA10_XR) */
   bool srgb;
   /* R10Unorm_X6 / RG10Unorm_X12 (576-579, N13): bpp 2 or 4, one or two 16-bit words, each a 10-bit unorm code in
    * bits 6-15 (code / 1023), the low 6 bits unread and written zero */
   bool x6;
   /* RGB10A8_2P_XR10 (550, 551): its alpha plane, one byte a pixel; NULL for the one-plane formats */
   uint8_t *alpha_cpu;
   uint64_t alpha_gpu, alpha_pitch;
   uint8_t *mirror; /* the packed rows as last converted, width * bpp bytes each (then width alpha bytes) */
   bool mirror_valid;
   struct mm_xr_stats stats;
   /* a two-plane YCbCr texture (N13, held/ycbcr.h): plane 0 is the luma plane at cpu/gpu/pitch, plane 1 the chroma
    * plane at alpha_cpu/alpha_gpu/alpha_pitch, alpha_rows rows of it; the mirror holds the luma rows (row_bytes each)
    * then the chroma rows (alpha_row_bytes each), dirty one flag a row of each */
   bool is_ycc;
   struct mo_ycc ycc;
   uint64_t alpha_rows, row_bytes, alpha_row_bytes;
   uint8_t *dirty;
   uint16_t *to_half; /* the half of each step of the format's grid (mo_ycc_den + 1 of them) */
   uint8_t *scratch;  /* a store's converted luma row then chroma row, compared with the mirror's */
   /* the surface's planes as made (the matrix resolved, the frontend's string not kept): an _sRGB-twin view is another
    * conversion over the same planes */
   struct NmbSurfacePlane sp;
   int matrix;
   /* over plane 1 of an unpacked surface whose chroma is not halved vertically (the bridge's reading of it): its codes
    * are the luma, the chroma codes zero (zero, a private zeroed row read at pitch 0) */
   bool ycc_plane1;
   uint8_t *zero;
   /* P7: the shadow's memory, cached pages of this process imported as a no-copy buffer (mo_shadow_new); NULL when the
    * shadow is the driver's write-combined memory, which the processors read back at about 25 MB/s */
   NmbBuffer *shadow_buf;
   void *shadow_mem;
   uint64_t shadow_len;
   struct mo_conv_tex *gc; /* G1: the GPU conversions' textures over its planes and shadow (mo_conv_tex_get) */
};

/* The conversion tables, made once: an XR code to a half and a half to an XR code, for colour (linear and sRGB) and
 * alpha. 3 * 128 KiB + 6 KiB. */
struct mo_xr_code_tables {
   uint16_t to_half[3][1024]; /* [0] colour, [1] sRGB colour, [2] alpha */
   uint16_t to_code[3][65536];
   uint16_t a8_to_half[256];  /* RGB10A8_2P_XR10's alpha byte: byte / 255 */
   uint8_t half_to_a8[65536]; /* and back: round(a * 255), a clamped to [0, 1], a NaN 0 */
   /* R10Unorm_X6 / RG10Unorm_X12: [0] code / 1023, [1] the sRGB decode of code / 1023; to_x6 a half to its code,
    * the value clamped to [0, 1] (a NaN 0), [1] encoded first, rounded to nearest */
   uint16_t x6_to_half[2][1024];
   uint16_t to_x6[2][65536];
};

/* The device's: the atlas, the vertex function, a pipeline per key (made at first use, kept) */
struct mo_conv_dev {
   pthread_mutex_t lock;
   bool tried, failed;
   NmbTexture *lut;
   NmbSampler *smp; /* nearest, bound at each slot (the compiler counts a sampler per texture; txf reads none) */
   NmbFunction vs;
   struct {
      struct mm_conv_key key;
      NmbRenderPipeline *rp;
   } rp[64];
   unsigned nr_rp;
};

/* A texture's: the shadow as RGBA16Uint, the planes as integer textures (held/conv.h), the keys of its passes */
struct mo_conv_tex {
   bool ok;
   NmbTexture *shadow, *a, *b;
   struct mm_conv_key load, store[2];
   unsigned nr_store;
   uint32_t push[4]; /* the chroma plane's last column and row */
   uint32_t store_w[2], store_h[2];
};

/* The command buffer's entry for a held texture (made when absent) */
struct mo_conv_cbt {
   NmbTexture *t;
   bool current, store;
};

/* -- codes.c -- */

uint16_t mo_half_from_float(float f);
float mo_half_to_float(uint16_t h);
extern struct mo_xr_code_tables mo_xr_tables;
extern pthread_once_t mo_xr_tables_once;
void mo_xr_tables_make(void);
void mo_xr_row_to_half(const struct mo_xr *xr, const uint8_t *in, const uint8_t *alpha, uint16_t *out,
                       uint64_t width);
void mo_xr_row_from_half(const struct mo_xr *xr, const uint16_t *in, uint8_t *out, uint8_t *alpha, uint64_t width);

/* -- shadow.c -- */

NmbTexture *mo_texture_new_held(NmbDevice *d, const struct NmbTextureDescriptor *desc);
uint32_t mo_xr_bytes_per_pixel(uint64_t format);
NmbTexture *mo_xr_root(NmbTexture *t);
unsigned mo_xr_ranges(const struct mo_xr *xr, uint64_t height, struct mm_range r[2]);
void mo_xr_sync(NmbDevice *d, const struct mo_xr *xr, uint64_t height);
bool mo_conv_plane_ok(uint64_t gpu, uint64_t pitch);
NmbTexture *mo_shadow_new(NmbDevice *d, const struct NmbTextureDescriptor *held, struct mo_xr *xr, bool gpu_converts);
void mo_shadow_clean(NmbTexture *t, uint64_t lo, uint64_t hi);
void mo_xr_pass(const struct mmd_pass *rec, bool after);
bool mo_xr_note(NmbEncoder *e, NmbTexture *t, bool load, bool store, bool discard);
void mo_xr_uses_release(struct mmd_xr_use *xr, unsigned n);
void mo_xr_free(struct mo_xr *xr);
bool mo_ycc_target_ok(NmbTexture *t, unsigned i);

/* -- xr.c -- */

NmbTexture *mo_texture_new_xr(NmbBuffer *b, const struct NmbTextureDescriptor *desc, uint64_t offset,
                              uint64_t bytes_per_row, uint64_t alpha_offset, uint64_t alpha_bytes_per_row);

/* -- ycbcr.c -- */

extern pthread_once_t mo_ycc_tables_once;
void mo_ycc_tables_make(void);
void mo_ycc_load(NmbTexture *t);
void mo_ycc_store(NmbTexture *t);
NmbTexture *mo_texture_new_ycc(NmbBuffer *b, const struct NmbTextureDescriptor *desc, const struct NmbSurfacePlane *sp,
                               int matrix);

/* -- tables.c -- */

extern uint64_t mo_conv_n_loads, mo_conv_n_stores, mo_conv_n_cpu;
bool mo_conv_on(void);
void mo_conv_dev_destroy(NmbDevice *d);
struct mo_conv_dev *mo_conv_dev_get(NmbDevice *d);
NmbRenderPipeline *mo_conv_pipeline(NmbDevice *d, struct mo_conv_dev *g, const struct mm_conv_key *key);

/* -- convert_gpu.c -- */

void mo_conv_tex_free(struct mo_conv_tex *g);
void mo_conv_before(NmbCommandBuffer *cb, struct mmd_pass *rec);
bool mo_conv_commit(NmbCommandBuffer *cb);

#endif /* NM_HELD_H */
