/* SPDX-License-Identifier: MIT */
/*
 * Metal's formats and state objects as a GPU has them: what it can do with a pixel format, and samplers, blending and
 * depth/stencil states packed once, when they are made, for every draw after.
 */
#ifndef MM_STATE_H
#define MM_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include "mm_driver.h"
#include "mm_shader.h"

#ifdef __cplusplus
extern "C" {
#endif

struct NmbColorAttachment;
struct NmbDepthStencilDescriptor;

struct mm_format {
   bool supported;
   const char *reason; /* why it is not supported, or what to know about it; NULL: nothing */
   uint32_t block_w, block_h, bytes_per_block, planes;
   bool texturable, render_target, linear_filter, srgb, depth_stencil;
   bool held_as_rgba16f; /* no format of this GPU: held as RGBA16Float (src/held) */
};
/* What the GPU can do with an MTLPixelFormat. False for a value that is none (and *out is all zero but its reason). */
bool mm_format_info(uint64_t mtl_format, struct mm_format *out);

/* A sampler's words (mm_sampler_new_packed takes them), from Metal's values. False: a value the GPU cannot sample with. */
bool mm_sampler_pack(const struct mm_own_sampler *, uint32_t words[8]);

/* An attachment's blending and write mask, for a target held in mtl_format. False: a value outside Metal's. */
bool mm_blend_pack(uint64_t mtl_format, const struct NmbColorAttachment *, struct mm_blend_state *out);

/* A depth/stencil state. Metal's two sides are independent of one another. False: a value outside Metal's. */
bool mm_depth_stencil_pack(const struct NmbDepthStencilDescriptor *, struct mm_depth_stencil *out);

#ifdef __cplusplus
}
#endif
#endif /* MM_STATE_H */
