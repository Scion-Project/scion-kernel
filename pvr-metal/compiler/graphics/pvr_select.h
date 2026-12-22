/* SPDX-License-Identifier: MIT-0 */
/* Instructions for what pvr_stage.h leaves to them: vertices (pvr_select_vertex.c), fragments (pvr_select_fragment.c). */
#ifndef PVR_SELECT_H
#define PVR_SELECT_H

#include "pvr_nir_select.h"

/* false: not one of its own */
bool pvr_select_vertex(struct pvr_nir *c, nir_intrinsic_instr *in);
bool pvr_select_fragment(struct pvr_nir *c, nir_intrinsic_instr *in);

/* what a fragment does before anything else */
void pvr_select_fragment_start(struct pvr_nir *c);

#endif /* PVR_SELECT_H */
