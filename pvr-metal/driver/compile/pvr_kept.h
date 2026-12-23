/* SPDX-License-Identifier: MIT-0 */
/* Compiled shaders on the disk (native-metal's mesa/shader_cache.h): a program's structure, its facts, and its arrays. */
#ifndef PVR_KEPT_H
#define PVR_KEPT_H

#include "pvr_compile.h"

/* false: there is none, or it is not whole */
bool pvr_kept_load(struct mm_device *dev, const blake3_hash key, struct pvr_compiled *out);
void pvr_kept_store(struct mm_device *dev, const blake3_hash key, const struct pvr_compiled *made);

#endif /* PVR_KEPT_H */
