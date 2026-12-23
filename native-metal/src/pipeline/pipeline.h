/* SPDX-License-Identifier: MIT */
/* Libraries, functions and pipelines. */
#ifndef NM_PIPELINE_H
#define NM_PIPELINE_H

#include "objects.h"
#include "held/conv.h"

struct NmbLibrary {
   NmbDevice *device;
   struct mm_air_library *air; /* NULL: the built-in library */
};

struct NmbFunction {
   enum mm_builtin_shader kind;
   uint64_t type;
   const struct mm_conv_key *conv; /* MM_FS_CONVERT (G1): the conversion, read while a pipeline is made */
   struct mm_air_function *air; /* NULL: a built-in function */
};

/* A function's samplers past the ones the encoder binds: its own (`constexpr sampler`, made with the pipeline) and,
 * for every index it does not declare, a filler -- the compiler counts as many samplers as textures (pan_compiler.c:
 * sampler_count = texture_count), and Metal binds only those the function names. */
struct mo_samplers {
   uint32_t api;                                /* the [[sampler(n)]] the function declares: the encoder's */
   struct mm_sampler *own[MM_MAX_TEXTURES];     /* its own, by the translator's index */
   struct mm_sampler *filler;                   /* for the indices it declares not at all */
};

struct mo_stage_textures {
   struct mo_samplers samplers;
   uint32_t d3;         /* bit n: texture n is texture3d */
   uint32_t cube;       /* bit n: texture n is texturecube or depthcube */
   uint32_t tex_count, samp_count;
};

struct NmbRenderPipeline {
   struct mm_pipeline *p;
   uint32_t slot_buffer[4]; /* encoder vertex buffer index (Metal's) of each of the pipeline's buffer slots */
   uint32_t slots;
   struct mo_stage_textures stages[2]; /* [0] vertex, [1] fragment */
};

/* A kernel, compiled once for every threadgroup size (src/air.c mm_compile_air_kernel): the size and the grid come from
 * the driver's table at each dispatch, device buffers are global memory at the addresses there. What it does not do
 * is refused by name when the pipeline is made: texture writes (v6's attribute images), SIMD-group functions (a
 * Bifrost group is 4 threads), a device buffer chosen at run time. */
struct NmbComputePipeline {
   NmbDevice *device;
   struct mm_kernel *k;
   uint64_t max_threads;
   struct mo_samplers samplers;
   uint32_t textures_3d; /* bit n: the kernel's texture n is a texture3d (mo_textures_3d) */
   uint32_t textures_cube; /* bit n: ... a texturecube or depthcube (mo_textures_cube) */
};

/* -- library.c -- */

extern const char mmd_builtin_magic[sizeof(MM_BUILTIN_LIBRARY)];

/* -- stage.c -- */

uint32_t mo_textures_3d(const struct mm_air_function *fn);
uint32_t mo_textures_cube(const struct mm_air_function *fn);
bool mo_samplers_make(NmbDevice *d, const char *call, const struct mm_air_function *fn, struct mo_samplers *out);
void mo_samplers_free(struct mo_samplers *s);
void mo_samplers_bind(const struct mo_samplers *s, struct mm_sampler *const bound[MM_MAX_TEXTURES],
                      struct mm_sampler *out[MM_MAX_TEXTURES], uint32_t n);

/* -- render_pipeline.c -- */

bool mo_archive_lookup_only(const struct NmbPipelineOptions *options);
void mo_archive_missed(const char *call, const struct NmbPipelineOptions *options);

#endif /* NM_PIPELINE_H */
