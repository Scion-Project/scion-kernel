/* SPDX-License-Identifier: MIT */
/*
 * Pipelines: a vertex and a fragment function with the state they are drawn with, or a kernel.
 */
#ifndef MM_PIPELINE_H
#define MM_PIPELINE_H

#include <stdbool.h>
#include <stdint.h>

#include "mm_device.h"
#include "mm_shader.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MM_MAX_COLORS 4 /* colour attachments a pass and a pipeline take (backboardd's drawable passes use three) */

struct mm_vertex_attribute {
   uint32_t format; /* MTLVertexFormat: 29 float2, 30 float3, 31 float4 */
   uint32_t offset;
   uint32_t buffer;
};

struct mm_pipeline_desc {
   enum mm_builtin_shader vs, fs;
   const struct mm_air_function *vs_air, *fs_air; /* when set, instead of the built-in vs / fs */
   /* MM_VISIBLE: each stage's linked functions (MTLLinkedFunctions.functions and .privateFunctions), visible
    * functions the stage's AIR calls by name; read while the pipeline is made */
   const struct mm_air_function *const *vs_linked, *const *fs_linked;
   uint32_t vs_linked_count, fs_linked_count;
   uint64_t color_formats[MM_MAX_COLORS]; /* MTLPixelFormat of each colour attachment, 0: none (0 must be set) */
   uint32_t attribute_count;
   struct mm_vertex_attribute attributes[8];
   uint32_t buffer_stride[4];
   float solid_color[4]; /* MM_FS_SOLID only */
   const struct mm_conv_key *conv; /* MM_FS_CONVERT only (held/conv.h): read while the pipeline is made */
   /* Each colour attachment's blending, as mali-metal/tables translates Metal's (fixed function only; set: false is
    * blending off with every channel written). */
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
   } blend[MM_MAX_COLORS];
   /* MM_DEPTH=1: MTLPixelFormat of the depth and of the stencil attachment the pipeline draws with (0: none):
    * Depth16Unorm 250 or Depth32Float 252, Stencil8 253. With one set, colour attachment 0 may be absent (a depth-only
    * pipeline). */
   uint64_t depth_format, stencil_format;
   uint32_t sample_count; /* MM_MSAA=1: rasterSampleCount, 4 (0 or 1: one); the pass's must be the same */
   bool alpha_to_coverage; /* alphaToCoverageEnabled: render target 0's alpha masks the samples a fragment covers */
};

struct mm_pipeline *mm_pipeline_new(struct mm_device *, const struct mm_pipeline_desc *);
void mm_pipeline_destroy(struct mm_pipeline *);
/* What the pipeline compiled to, for the tests. */
uint32_t mm_pipeline_vs_size(const struct mm_pipeline *);
uint32_t mm_pipeline_fs_size(const struct mm_pipeline *);
void mm_pipeline_counts(const struct mm_pipeline *, uint32_t *fs_textures, uint32_t *fs_samplers);
void mm_pipeline_vs_counts(const struct mm_pipeline *, uint32_t *vs_textures, uint32_t *vs_samplers);

/* A kernel compiled for every threadgroup size: the size and the grid are read from the driver's table at run time,
 * so one binary serves every dispatch. Device buffers are global memory at the addresses in that table. */
struct mm_kernel;
struct mm_kernel *mm_kernel_new(struct mm_device *, const struct mm_air_function *);
void mm_kernel_destroy(struct mm_kernel *);
struct mm_kernel_props {
   uint32_t static_threadgroup_bytes; /* the kernel's own threadgroup arrays */
   bool threadgroup_arg;              /* a [[threadgroup(0)]] argument, sized by setThreadgroupMemoryLength: */
   uint32_t threadgroup_arg_base;     /* where it starts, past the arrays */
   uint32_t device_buffers;           /* bit n: buffer n is a `device` argument (read or written) */
   uint32_t constant_buffers;         /* bit n: buffer n is a `constant` argument */
   uint32_t textures, samplers;       /* the tables' lengths */
   uint32_t images;                   /* bit n: texture n is written or read as an image (access::write, read_write) */
   uint32_t work_registers, scratch_bytes;
};
void mm_kernel_get_props(const struct mm_kernel *, struct mm_kernel_props *);

#define MM_DISPATCH_MAX_THREADS 256 /* Metal's maxTotalThreadsPerThreadgroup here (MO_THREADS_PER_GROUP) */
#define MM_DISPATCH_MAX_WLS 32768   /* Metal's maxThreadgroupMemoryLength here (the device's answer, PanVK's maxComputeSharedMemorySize) */

#ifdef __cplusplus
}
#endif
#endif /* MM_PIPELINE_H */
