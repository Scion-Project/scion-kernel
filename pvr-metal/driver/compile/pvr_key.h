/* SPDX-License-Identifier: MIT-0 */
/* A compiled shader's key: a hash of everything it depends on. */
#ifndef PVR_KEY_H
#define PVR_KEY_H

#include "pvr_compile.h"

/* another number whenever the same function would be compiled to something else, or an entry holds something else */
#define PVR_CACHE_VERSION       5u

void pvr_key_kernel(blake3_hash key, const struct mm_air_function *function);
void pvr_key_fragment(blake3_hash key, const struct pvr_source *source, const struct mm_air_function *vertex, const struct pvr_fragment_state *state);
void pvr_key_vertex(blake3_hash key, const struct pvr_source *source, const struct pvr_vertex_state *state);

#endif /* PVR_KEY_H */
