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

#include <stdint.h>

#define PVR71_CJ_WORDS          32u             /* 120 bytes, and 8 so that the ring stays in sixteens */
#define PVR71_CJ_BORDERS        0x8u            /* 64-bit addresses, >> 2: the colours beyond an image's edge */
#define PVR71_CJ_YUV            0x10u           /* ... and the factors for video's colours */
#define PVR71_CJ_LIST           0x18u           /* 64-bit addresses: the list of blocks (hakios.pvr_cdm.h) */
#define PVR71_CJ_STACK          0x20u           /* 2 KiB for shaders that call others */
#define PVR71_CJ_SHARED         0x28u           /* registers all instances share */
#define PVR71_CJ_SHARED_STOCK   0x1402083ull    /* ... the stock driver's for 64 of them */
#define PVR71_CJ_STATE          0x30u           /* 1 KiB for a job that is interrupted */
#define PVR71_CJ_SCRATCH        0x48u           /* how many tasks of a cluster have memory of their own at once, and how much */
#define PVR71_CJ_TIMES          0x50u           /* how often the list is gone through */
#define PVR71_CJ_STACK_BYTES    0x800u
#define PVR71_CJ_STATE_BYTES    0x400u

/* Scratch, the memory a shader's instances have for themselves (pvr-metal/compiler/ir/pvr_scratch.h). A task takes 128
 * times what an instance has, and each cluster has this much for its tasks */
#define PVR71_SCRATCH_CLUSTER   0x200000u
#define PVR71_SCRATCH_LEAST     592u            /* the least the stock driver was seen to give an instance */
#define PVR71_SCRATCH_MOST      (PVR71_SCRATCH_CLUSTER / 128u)

struct pvr_compute_job {
	uint64_t list, stack, state, borders, yuv;      /* addresses in the job's address space */
	uint32_t scratch;                               /* pvr_compute_scratch() of the largest shader in the list, or 0 */
};

/* what an instance gets whose shader needs `bytes`; 0: none, or more than there can be */
static inline uint32_t
pvr_compute_scratch(uint32_t bytes)
{
	if (bytes == 0 || bytes > PVR71_SCRATCH_MOST) {
		return 0;
	}
	return bytes < PVR71_SCRATCH_LEAST ? PVR71_SCRATCH_LEAST : (bytes + 15u) & ~15u;
}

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
	    (j->scratch != 0 && pvr_compute_scratch(j->scratch) != j->scratch)) {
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
	if (j->scratch != 0) {
		pvr_compute_put(body, PVR71_CJ_SCRATCH, (uint64_t)j->scratch << 32 | PVR71_SCRATCH_CLUSTER / (128u * j->scratch));
	}
	pvr_compute_put(body, PVR71_CJ_TIMES, 1);
	return 0;
}

#endif /* _HAKIOS_PVR_FWIF_71_COMPUTE_H_ */
