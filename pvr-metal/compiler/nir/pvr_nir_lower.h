/* SPDX-License-Identifier: MIT-0 */
/* NIR made simple enough for pvr_nir_*.c: one number at a time, 32 bits each, no SSA between blocks. */
#ifndef PVR_NIR_LOWER_H
#define PVR_NIR_LOWER_H

#include "nir.h"

void pvr_nir_lower(nir_shader *nir);

#endif /* PVR_NIR_LOWER_H */
