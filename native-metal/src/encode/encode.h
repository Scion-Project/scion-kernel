/* SPDX-License-Identifier: MIT */
/* Encoders, and what is bound in them. */
#ifndef NM_ENCODE_H
#define NM_ENCODE_H

#include "objects.h"
#include "mm_argbuf.h"
#include "mm_state.h"

struct mmd_xr_use;

struct NmbFence {
   NmbDevice *device;
};

/* MTLCullMode, MTLWinding and MTLTriangleFillMode */
enum { MO_CULL_NONE, MO_CULL_FRONT, MO_CULL_BACK };
enum { MO_WINDING_CW, MO_WINDING_CCW };
enum { MO_FILL_FILL, MO_FILL_LINES };

#define MMD_MAX_VB 31
struct NmbEncoder {
   NmbCommandBuffer *cb;
   struct mm_pass *pass; /* NULL: a blit encoder */
   unsigned first_blit;  /* a blit encoder: the command buffer's first blit that is its own */
   bool compute;         /* a compute encoder: pass is mm_compute_begin's, its bindings are slot 0's */
   NmbRenderPipeline *pipeline;
   NmbComputePipeline *kernel;
   uint32_t threadgroup_length; /* setThreadgroupMemoryLength:atIndex:0 */
   uint32_t bind_mask[2], bytes_mask[2], vb_mask;
   uint32_t tex_mask[2], samp_mask[2];
   double viewport[6];
   uint32_t scissor[4];
   uint32_t cull_mode, winding, fill_mode; /* setCullMode:, setFrontFacingWinding:, setTriangleFillMode: */
   bool scissor_empty;                      /* setScissorRect: of width or height 0: draws are skipped */
   /* State that only acts on a depth/stencil attachment (none can be made yet: such a pass refuses at
    * render_encoder_new), recorded, so the calls are not refusals and the draw can use them the day the attachment
    * exists; and the blend colour, which each draw passes to its fragment function's FAU (a blend shader reads it). */
   struct mm_depth_stencil ds;
   bool ds_set;
   uint32_t stencil_ref[2]; /* front, back */
   float depth_bias[3];     /* bias, slope scale, clamp */
   float blend_color[4];
   struct mmd_xr_use *xr; /* the extended-range textures over buffers the pass reads or writes (N11) */
   unsigned nr_xr;
   /* Larger per-slot tables at the tail; only active indices in the bitmasks are zeroed on encoder reuse. */
   uint64_t vb[MMD_MAX_VB], vb_size[MMD_MAX_VB];
   /* Metal's buffer argument tables, [0] vertex (or a compute encoder's kernel) [1] fragment: the buffer (for setBuffer offsets) and what the draw
    * binds; setBytes: copies live in bytes[][] (reused across passes in a CB) until the draw copies them on. */
   NmbBuffer *buffer[2][MM_MAX_BUFFERS];
   struct mm_buffer_binding bind[2][MM_MAX_BUFFERS];
   void *bytes[2][MM_MAX_BUFFERS];
   size_t bytes_cap[2][MM_MAX_BUFFERS];
   struct mm_image *textures[2][MM_MAX_TEXTURES];
   struct mm_sampler *samplers[2][MM_MAX_SAMPLERS];
};

struct NmbDepthStencil {
   struct mm_depth_stencil st;
};

/* Metal's null texture: a 1x1 texture of zeros (transparent black), made once a device, bound at every texture slot a
 * draw or dispatch leaves empty. Metal never asks an application to bind a texture its function does not sample, and
 * Bifrost counts textures up to the highest index a function uses (pan_compiler.c: texture_count =
 * BITSET_LAST_BIT(textures_used)): QuartzCore's image_rect_blit_frag samples texture 3 alone, so slots 0-2 need a
 * descriptor although nothing is bound there. The AIR front end also reserves a slot past a function's own textures
 * for air.get_null_texture_* (air_resource.null_texture: "the runtime owes it a 1x1 zero-filled texture") --
 * QuartzCore's Vfx functions declare 0..14 and read 15. A slot the function does sample and the application left
 * unbound is undefined in Metal; here it reads zero, never another texture's memory. A slot the function declares a
 * texture3d (QuartzCore's colour cubes) gets a 1x1x1 3D image, so the descriptor's dimension is the one its sample
 * instruction has; every other slot the 1x1 2D one (a 1D slot too: Mesa's v6 descriptor of a 1x1 2D image). */
enum mo_null_kind { MO_NULL_2D, MO_NULL_3D, MO_NULL_CUBE };

/* -- bind.c -- */

void mo_encoder_destroy(NmbEncoder *e);
NmbEncoder *mo_encoder_take(NmbCommandBuffer *cb);
void mo_encoder_return(NmbCommandBuffer *cb, NmbEncoder *e);

struct mm_buffer_binding mo_buffer_bound(NmbBuffer *b, uint64_t offset);
bool mo_texture_bound(NmbEncoder *e, NmbTexture *t, uint32_t index);

/* -- argument_buffers.c -- */

/* A stage's tables, as a draw or a dispatch hands them on: the encoder's bindings are in them */
struct mo_bound {
   struct mm_buffer_binding *buffers;
   uint32_t *buffer_mask;        /* or NULL: a buffer without a size is none */
   struct mm_image **textures;
   struct mm_sampler **samplers;
   uint32_t *written;            /* a kernel's textures that it may write, or NULL */
};
bool mo_argbuf_bind(NmbEncoder *e, unsigned stage, const struct mm_argbuf *argbuf, struct mm_sampler *filler,
                    const struct mo_bound *to);

/* -- merge.c -- */

int mo_pass_merge_mode(void);
void mo_pass_merge_try(NmbCommandBuffer *cb, NmbEncoder *e, int mode, uint64_t px);

/* -- draw.c -- */

struct mm_image *mo_null_image(NmbDevice *d, enum mo_null_kind kind);

#endif /* NM_ENCODE_H */
