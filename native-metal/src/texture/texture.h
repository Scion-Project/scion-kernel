/* SPDX-License-Identifier: MIT */
/* Textures and samplers. */
#ifndef NM_TEXTURE_H
#define NM_TEXTURE_H

#include "memory/memory.h"
#include "support/refs.h"

struct mo_xr;

struct NmbTexture {
   NmbDevice *device;
   struct mm_bo bo; /* owned storage (size 0 when on a buffer) */
   NmbBuffer *on; /* the buffer it is a view of (held until the texture goes), or NULL */
   uint64_t base, row_pitch;
   struct NmbTextureDescriptor desc;
   struct mm_image *image;
   NmbTexture *of;                /* a texture view: the texture it views (held until the view goes) */
   uint64_t purgeable;            /* MTLPurgeableState as last set: 0 means non-volatile (never set) */
   unsigned refs;                 /* the frontend's reference and one for each view of it each pass that notes it, and
                                   * each command buffer that found it by its name (support/refs.h) */
   struct mo_heap_ref heap;
   struct mm_image *level_view[16]; /* a render pass attachment's level above 0, made at first use */
   struct mm_image **layer_view;    /* a 2D array's (or cube's) slice of a level as a pass's target: layers x levels */
   struct mo_xr *xr;                /* an extended-range texture over a buffer: its packed memory (N11) */
   NmbTexture *keep; /* a two-plane YCbCr texture's view as its _sRGB twin: the texture it views (held until it goes) */
   /* N13: its memory came from the cache (mo_bo_take) and holds a released texture's bytes, one bit a level (a 2D
    * texture's levels each; bit 0 the whole memory of any other): a level is zeroed before the first use that reads
    * any of it (mo_texture_fresh), not at all when the first use writes all of it (mo_texture_written) */
   uint16_t stale;
   /* AFBC (on unless MM_AFBC=0): afbc_used once its image went to the GPU (an attachment, a binding, a view), after which a CPU
    * blit cannot demote it to linear; afbc_old, the AFBC image a demotion replaced (freed with the texture) */
   bool afbc_used;
   struct mm_image *afbc_old;
   unsigned first_level; /* a view: its level 0 is this level of the texture whose memory it is */
   NmbTexture *stencil; /* Depth32Float_Stencil8 (MM_DEPTH): its Stencil8 half; the texture itself is the Depth32Float one */
   bool named;          /* its resource ID was asked for (memory/named.h) */
   uint32_t swizzle;    /* Metal's swizzle (mm_texture_swizzle), 0 for none: given again to an image that replaces its own */
};

struct NmbSampler {
   struct mm_sampler *s; /* first: mali-metal/tests looks at it there */
   NmbDevice *device;
   unsigned refs;
   bool named; /* as a texture's */
};

/* The texture whose memory a texture (or a view of it) is */
static inline NmbTexture *
mo_texture_owner(const NmbTexture *t)
{
   while (t && t->of)
      t = t->of;
   return (NmbTexture *)t;
}

/* t's image goes to the GPU (afbc_used): said by any thread that encodes with it, or makes a view of it */
static inline void
mo_texture_to_gpu(NmbTexture *t)
{
   __atomic_store_n(&mo_texture_owner(t)->afbc_used, true, __ATOMIC_RELAXED);
}

/* -- format.c -- */

uint32_t mo_bytes_per_pixel(uint64_t format);
uint32_t mo_block(uint64_t format, uint32_t *bw, uint32_t *bh);
bool mo_compressed(uint64_t format);
bool mo_block_region(const char *call, uint64_t format, uint64_t x, uint64_t y, uint64_t w, uint64_t h, uint32_t lw,
                     uint32_t lh);
uint64_t mo_row_pitch(uint64_t format, uint64_t width);
uint64_t mo_held_format(uint64_t format);
bool mo_two_plane_ycbcr(uint64_t format);
uint64_t mo_pipeline_format(uint64_t format);
uint64_t mo_texture_format(const NmbTexture *t);
bool mo_texture_held(const NmbTexture *t, const char *call, const char *what);

/* -- texture.c -- */

bool mo_texture_desc_ok(const struct NmbTextureDescriptor *t, bool own_memory);
NmbTexture *mo_texture_make(NmbDevice *d, const struct NmbTextureDescriptor *desc, NmbBuffer *on, uint64_t base,
                            uint64_t row_pitch, struct mm_bo *owned, bool afbc);
uint64_t mo_texture_bytes(NmbDevice *d, const struct NmbTextureDescriptor *desc);
bool mo_ycc_elsewhere(const struct NmbTextureDescriptor *desc, const char *call);

/* -- fresh.c -- */

void mo_texture_fresh(const NmbTexture *t, unsigned first, unsigned count);
void mo_texture_fresh_all(const NmbTexture *t);
void mo_texture_written(const NmbTexture *t, unsigned l);

/* -- afbc.c -- */

extern uint64_t mo_afbc_made, mo_afbc_demoted, mo_afbc_refused, mo_afbc_zeroed, mo_afbc_zeroed_bytes, mo_afbc_unmapped;
bool mo_afbc_zero_on(void);
bool mo_texture_use_afbc(const struct NmbTextureDescriptor *desc);
bool mo_afbc_settle(const char *call, NmbTexture *t);

/* -- surface.c -- */

const char *mo_fourcc(uint32_t code, char out[5]);

/* -- view.c -- */

struct mm_image *mo_texture_level_image(NmbTexture *t, uint64_t level);
struct mm_image *mo_texture_slice_image(NmbTexture *t, uint64_t level, uint64_t slice);

/* -- region.c -- */

uint8_t *mo_texture_cpu(const NmbTexture *t);
bool mo_texture_level(const NmbTexture *t, uint64_t level, uint32_t *w, uint32_t *h, uint64_t *offset,
                      uint32_t *pitch);

#endif /* NM_TEXTURE_H */
