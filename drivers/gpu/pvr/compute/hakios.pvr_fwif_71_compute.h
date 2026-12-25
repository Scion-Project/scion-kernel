/* SPDX-License-Identifier: MIT-0 */
/*
 * A compute job as the firmware of the PowerVR core 71.2.2448.1212 takes it (PVR71_JOB_COMPUTE in a queue on
 * PVR71_ENGINE_COMPUTE): what it puts into the core's registers before the work starts. For interface version 41 and
 * no other, as hakios.pvr_fwif_71.h. Plain C with no kernel headers (tools/pvr_program_test.c).
 *
 * Source: measured on the jobs the stock driver sends for shaders of this project's own.
 */
#ifndef _HAKIOS_PVR_FWIF_71_COMPUTE_H_
#define _HAKIOS_PVR_FWIF_71_COMPUTE_H_

#include "hakios.pvr_scratch.h"

#include <stdint.h>

#define PVR71_CJ_WORDS          32u             /* 120 bytes, and 8 so that the ring stays in sixteens */
#define PVR71_CJ_BORDERS        0x8u            /* 64-bit addresses, >> 2: the colours beyond an image's edge */
#define PVR71_CJ_YUV            0x10u           /* ... and the factors for video's colours */
#define PVR71_CJ_LIST           0x18u           /* 64-bit addresses: the list of blocks (hakios.pvr_cdm.h) */
#define PVR71_CJ_STACK          0x20u           /* 2 KiB for shaders that call others */
#define PVR71_CJ_SHARED         0x28u           /* registers all instances share */
/* ... the stock driver's for 64 of them. The firmware reads this only when it puts a job aside for another one, which it is
 * not allowed to (none of the switching bits is in PVR71_OD_TWO_CATALOGUES's word). Whoever allows it has to say the most
 * shared registers any shader of the job has here, in 64s from bit 13 on, and give jobs of vertices programs that save
 * and restore theirs: FreeSilicon's Mesa driver lost registers on this core before it did (pull requests 276 and 316 of
 * github.com/freesilicon/mesa) */
#define PVR71_CJ_SHARED_STOCK   0x1402083ull
#define PVR71_CJ_STATE          0x30u           /* 1 KiB for a job that is interrupted */
#define PVR71_CJ_FLAGS          0x40u
#define PVR71_CJ_GROUP_WAITS    0x2u            /* ... a group of more than 128 instances waits for itself */
#define PVR71_CJ_ATOMICS        0x20u           /* ... a shader changes memory with atomics, whatever the group's size */
#define PVR71_CJ_SCRATCH        0x48u           /* how many tasks of a cluster have memory of their own at once, and how much */
#define PVR71_CJ_TIMES          0x50u           /* how often the list is gone through */
#define PVR71_CJ_STACK_BYTES    0x800u
#define PVR71_CJ_STATE_BYTES    0x400u

struct pvr_compute_job {
	uint64_t list, stack, state, borders, yuv;      /* addresses in the job's address space */
	uint32_t scratch;                               /* pvr_scratch() of the largest shader in the list, or 0 */
	uint32_t flags;                                 /* PVR71_CJ_GROUP_WAITS, PVR71_CJ_ATOMICS */
};

static inline void
pvr_compute_put(uint32_t body[PVR71_CJ_WORDS], uint32_t at, uint64_t value)
{
	body[at / 4] = (uint32_t)value;
	body[at / 4 + 1] = (uint32_t)(value >> 32);
}

/* 0, or -1: an address that is missing or not at a multiple of what the hardware needs */
static inline int
pvr_compute_body(uint32_t body[PVR71_CJ_WORDS], const struct pvr_compute_job *j)
{
	if (j->list == 0 || (j->list & 31) != 0 || j->stack == 0 || (j->stack & 0xff) != 0 || j->state == 0 ||
	    (j->state & 0x7f) != 0 || j->borders == 0 || (j->borders & 0x3f) != 0 || j->yuv == 0 || (j->yuv & 0x3f) != 0 ||
	    !pvr_scratch_valid(j->scratch)) {
		return -1;
	}
	for (uint32_t i = 0; i < PVR71_CJ_WORDS; i++) {
		body[i] = 0;
	}
	pvr_compute_put(body, PVR71_CJ_BORDERS, j->borders >> 2);
	pvr_compute_put(body, PVR71_CJ_YUV, j->yuv >> 2);
	pvr_compute_put(body, PVR71_CJ_LIST, j->list);
	pvr_compute_put(body, PVR71_CJ_STACK, j->stack);
	pvr_compute_put(body, PVR71_CJ_SHARED, PVR71_CJ_SHARED_STOCK);
	pvr_compute_put(body, PVR71_CJ_STATE, j->state);
	body[PVR71_CJ_FLAGS / 4] = j->flags;
	pvr_scratch_words(&body[PVR71_CJ_SCRATCH / 4], j->scratch);
	pvr_compute_put(body, PVR71_CJ_TIMES, 1);
	return 0;
}

#endif /* _HAKIOS_PVR_FWIF_71_COMPUTE_H_ */
