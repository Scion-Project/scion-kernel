/* SPDX-License-Identifier: MIT-0 */
/*
 * Scratch: memory an instance has for itself, for arrays and for values there is no register for. The words of the
 * instances of a task alternate, so that one instance's word and its next are PVR_SCRATCH_APART bytes apart. Where a
 * task's part is the core knows: it numbers the tasks that can run at once in a cluster.
 */
#ifndef PVR_SCRATCH_H
#define PVR_SCRATCH_H

#include "pvr_ir.h"

#define PVR_SCRATCH_APART       512u    /* 128 instances, a word each */

/* a register with the way from PVR_SHARED_SCRATCH to an instance's first word */
struct pvr_register pvr_scratch_start(struct pvr_ir *ir);
/* room for so many words more, and where: in bytes of the instance's own, a multiple of 4 */
uint32_t pvr_scratch_room(struct pvr_ir *ir, uint32_t words);
/* `value` is in scratch from now on: read in front of whatever reads it, stored behind whatever writes it */
bool pvr_scratch_spill(struct pvr_ir *ir, uint32_t value);

#endif /* PVR_SCRATCH_H */
