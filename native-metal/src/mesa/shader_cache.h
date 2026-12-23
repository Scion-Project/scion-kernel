/* SPDX-License-Identifier: MIT */
#ifndef NM_SHADER_CACHE_H
#define NM_SHADER_CACHE_H

#include <stdbool.h>
#include <stdint.h>

#include "util/mesa-blake3.h"
#include "util/u_dynarray.h"

/* A device's. The back end says whose the entries are (their directory's name) and what one holds: a version of its own
 * and the sizes of its two records. The key is a hash of everything a binary depends on, made by the back end too. */
struct mm_shader_cache {
   char dir[512]; /* or empty: nothing is kept */
   const char *driver;
   uint32_t version, info_size, layout_size;
   unsigned hits, stores;
};

/* In DIR, the frontend's own directory (nmb_device_open), or NULL */
void mm_shader_cache_open(struct mm_shader_cache *, const char *dir);
bool mm_shader_cache_load(struct mm_shader_cache *, const blake3_hash key, void *info, void *layout,
                          struct util_dynarray *code);
void mm_shader_cache_store(struct mm_shader_cache *, const blake3_hash key, const void *info, const void *layout,
                           const struct util_dynarray *code);
/* Whether this thread takes only what is there (mm_set_cache_only). _miss: it would have to compile FUNCTION; then true,
 * with the error set */
bool mm_shader_cache_only(void);
bool mm_shader_cache_only_miss(const char *function);

#endif /* NM_SHADER_CACHE_H */
