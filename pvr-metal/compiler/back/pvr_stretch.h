/* SPDX-License-Identifier: MIT-0 */
/* How long each value needs its registers, and which it can have. */
#ifndef PVR_STRETCH_H
#define PVR_STRETCH_H

#include "pvr_live.h"

#define PVR_TEMPS_MOST          248u

struct pvr_stretch {
	uint32_t value, from, to;       /* twice an instruction's place where it reads, one more where it writes */
	uint32_t banks, most;           /* where it can be, and in how many of the registers */
	uint32_t like;                  /* a value it is a copy of, or that is a copy of it */
	enum pvr_bank bank;
	uint32_t index;
	uint32_t cost;                  /* how often it is read and written, more in a loop */
	bool gone;                      /* to scratch */
	bool slow;                      /* something else than an arithmetic instruction makes it */
};

/* the stretch of every value, by its number. A value nothing names starts at UINT32_MAX */
void pvr_stretch_find(const struct pvr_ir *ir, const struct pvr_live *live, struct pvr_stretch *stretch);

#endif /* PVR_STRETCH_H */
