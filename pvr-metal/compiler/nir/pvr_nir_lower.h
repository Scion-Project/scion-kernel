/* SPDX-License-Identifier: MIT-0 */
/* NIR made simple enough for pvr_nir_*.c: one number at a time, 32 bits each, no SSA between blocks. */
#ifndef PVR_NIR_LOWER_H
#define PVR_NIR_LOWER_H

#include "nir.h"

void pvr_nir_lower(nir_shader *nir);

/* SIMD-groups (pvr_nir_subgroup.c); load_subgroup_invocation is an instance's number in its task behind it */
bool pvr_nir_lower_simd(nir_shader *nir);

/* arrays of a shader's own (pvr_nir_scratch.c): into registers or scratch, then to where its words are */
void pvr_nir_lower_arrays(nir_shader *nir);
void pvr_nir_lower_scratch(nir_shader *nir);

#endif /* PVR_NIR_LOWER_H */
