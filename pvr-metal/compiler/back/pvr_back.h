/* SPDX-License-Identifier: MIT-0 */
/*
 * From a shader with values (compiler/ir) to the words the core runs, one step after the other. Each returns false once
 * the shader is given up; pvr_ir.wrong says why.
 */
#ifndef PVR_BACK_H
#define PVR_BACK_H

#include "pvr_ir.h"

/* operands go where the instruction can have them, by way of a move where it cannot */
bool pvr_back_places(struct pvr_ir *ir);
/* what makes nothing anybody reads goes away */
bool pvr_back_dead(struct pvr_ir *ir);
/* every value gets registers: chains for the short ones, else temporaries, and scratch for those there is no room for */
bool pvr_back_registers(struct pvr_ir *ir);
/* what has to be waited for is */
bool pvr_back_waits(struct pvr_ir *ir);
/* the words, to be freed by the caller */
bool pvr_back_words(struct pvr_ir *ir, uint32_t **words, unsigned *count);

/* all of it */
bool pvr_back(struct pvr_ir *ir, uint32_t **words, unsigned *count);

#endif /* PVR_BACK_H */
