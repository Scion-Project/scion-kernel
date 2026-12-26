/* SPDX-License-Identifier: MIT */
/*
 * Shaders: the functions of a Metal library, and what each says of itself.
 */
#ifndef MM_SHADER_H
#define MM_SHADER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* This thread's pipeline creations take only what the shader cache holds (FailOnBinaryArchiveMiss with archives);
 * whether one missed since mm_set_cache_only. */
void mm_set_cache_only(bool on);
bool mm_cache_only_missed(void);

/* Shaders: M0 builds its two test programs with nir_builder (src/shaders.c); M0.5 brings AIR -> NIR. */
/* MM_FS_CONVERT (G1): a held format's conversion, its key in mm_pipeline_desc.conv (held/conv.h) */
enum mm_builtin_shader { MM_VS_POS_UV = 1, MM_FS_TEXTURED = 2, MM_FS_SOLID = 3, MM_FS_CONVERT = 4 };

/* Metal shaders (src/air.c): the functions of a library, a metallib (MTLB, or a universal file with an AIR slice) or
 * one bare AIR module, through the AIR front end (tools/mesa/air) and Mesa's Bifrost compiler. */
struct mm_air_library;
struct mm_air_function;
struct mm_air_library *mm_air_library_new(const void *bytes, size_t size, bool bare_air);
void mm_air_library_destroy(struct mm_air_library *);
unsigned mm_air_library_count(const struct mm_air_library *);
const char *mm_air_library_name(const struct mm_air_library *, unsigned index);
struct mm_air_function *mm_air_function_new(const struct mm_air_library *, const char *name);
/* A function specialized with Metal's function constant values (newFunctionWithName:constantValues:error:): by name,
 * or by [[function_constant(index)]] when name is NULL; type is MTLDataType, bytes the value, little-endian. A
 * required constant left unset or a type that does not match is refused. */
struct mm_function_constant {
   uint32_t index;
   const char *name;
   uint32_t type;
   uint8_t bytes[32];
};
struct mm_air_function *mm_air_function_specialize(const struct mm_air_library *, const char *name,
                                                   const struct mm_function_constant *, unsigned count);
/* How many function constants the function declares (the tests). */
unsigned mm_air_function_constant_count(const struct mm_air_function *);
void mm_air_function_destroy(struct mm_air_function *);
uint64_t mm_air_function_type(const struct mm_air_function *); /* MTLFunctionType: 1 vertex, 2 fragment, 3 kernel */
const char *mm_air_function_name(const struct mm_air_function *);
/* A function's own sampler (`constexpr sampler`), in Metal's vocabulary (MTLSamplerDescriptor's values). */
struct mm_own_sampler {
   uint32_t min_filter, mag_filter, mip_filter, address[3], compare, max_anisotropy, border_color;
   float lod_min, lod_max;
   bool normalized;
};
/* The function's samplers: the API's it declares (*api, a mask by [[sampler(n)]]) and its own (*own, a mask by the
 * index the translator gave each, past the API's; states[] their states). False, with the error set, for a state
 * this GPU cannot sample with. */
bool mm_air_function_samplers(const struct mm_air_function *fn, uint32_t *api, uint32_t *own,
                              struct mm_own_sampler states[16 /* MM_MAX_SAMPLERS */]);
/* A function's API bindings, for host tools that bind something at each (mm-pipelines' draws): buffers (constant and
 * device), sampled textures (one_d: a 1D texture) and the API's samplers; its own samplers, threadgroup memory,
 * storage images and what argument buffers name are not listed. Returns how many were written to out (at most max). */
struct mm_air_binding {
   uint32_t kind; /* 0 buffer, 1 texture, 2 sampler */
   uint32_t index, size;
   bool one_d;
   uint32_t air_kind; /* the front end's enum air_resource_kind, for a tool's diagnosis */
   const char *type_name;
};
unsigned mm_air_function_bindings(const struct mm_air_function *fn, struct mm_air_binding *out, unsigned max);
/* The bytes nmb_library_new takes as the built-in library (mm_vs_pos_uv, mm_fs_textured, mm_fs_solid: M0's shaders,
 * written with nir_builder); any other bytes are a metallib or bare AIR (src/air.c). */
#define MM_BUILTIN_LIBRARY "mali-metal:builtin"

#ifdef __cplusplus
}
#endif
#endif /* MM_SHADER_H */
