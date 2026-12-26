/* SPDX-License-Identifier: MIT */
/*
 * What the shared object layer (native-metal) takes from the driver it is built into: its name, what the device says
 * about itself, its limits, and the state objects as this GPU keeps them. Every GPU's back end has a header of this name.
 */
#ifndef MM_DRIVER_H
#define MM_DRIVER_H

#include <stdbool.h>
#include <stdint.h>

/* The driver's name: what every refusal and log line starts with */
#define MM_DRIVER "mali-metal"
#define MM_DEVICE_NAME "Mali-G72 MP18 (" MM_DRIVER ")"
#define MM_DEVICE_VENDOR "ARM"
#define MM_GPU_CORES 18 /* MP18 */

#define MM_MAX_BUFFER_LENGTH (256ull << 20) /* what one GPU address range below 4 GB gives a buffer here */
#define MM_LINEAR_ALIGN 64 /* a texture's base and rows over a buffer or a surface: what the driver's own use */
#define MM_IMAGES_IN_ROWS 1 /* every image is rows of texels: Mesa's linear layout (an AFBC one the CPU never reads) */
#define MM_MAX_TEXTURE_SIDE 16384
#define MM_MAX_TEXTURES 16 /* a function's textures, by Metal index (CoreAnimation's sample at most a few) */
#define MM_THREADS_PER_GROUP 256 /* compute: Bifrost runs 256 threads a workgroup at any register count */
#define MM_EXECUTION_WIDTH 4 /* a Bifrost v6 warp (pan_subgroup_size(6)) */
#define MM_THREADGROUP_MEMORY 32768 /* Bifrost's shared memory, as PanVK's maxComputeSharedMemorySize */

/* setTriangleFillMode: lines; without it, why not */
#define MM_FILL_LINES 0
#define MM_NO_FILL_LINES "Bifrost v6 has no wireframe polygon fill mode"
/* Why a format is no colour attachment, where the format's own entry does not say */
#define MM_NOT_A_TARGET "not a colour render target on Bifrost v6"

/* A colour attachment's blending, as mali-metal/tables translates Metal's (fixed function only; set: false is blending
 * off with every channel written). */
struct mm_blend_state {
   bool set;
   uint32_t equation; /* packed MALI_BLEND_EQUATION, the colour mask included */
   uint32_t color_mask; /* R 1, G 2, B 4, A 8; 0 turns the target's blend unit off */
   bool opaque, load_destination, alpha_zero_nop, alpha_one_store;
   /* shader: what v6's fixed-function unit cannot blend (a float target, MIN/MAX, a blend colour): a blend shader
    * of Metal's equation -- its operations and factors as MTLBlendOperation / MTLBlendFactor (rgb op, source,
    * destination, then alpha's) -- and `equation` unused */
   bool shader;
   uint8_t metal[6];
};

/* A depth/stencil state: the RENDERER_STATE's MULTISAMPLE_MISC and STENCIL_MASK_MISC words and its two STENCIL words */
struct mm_depth_stencil {
   uint32_t multisample_misc, stencil_mask_misc, stencil_front, stencil_back;
};

#endif /* MM_DRIVER_H */
