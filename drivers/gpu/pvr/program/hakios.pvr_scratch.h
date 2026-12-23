/* SPDX-License-Identifier: MIT-0 */
/*
 * Scratch: memory the instances of a shader have for themselves, for what does not fit into registers
 * (pvr-metal/compiler/ir/pvr_scratch.h). Vertices, fragments and workgroups each have a buffer of their own, and a job is
 * told how much of it one instance gets: that of the shader that needs most, for all of them. Plain C with no kernel
 * headers (tools/pvr_program_test.c).
 *
 * Source: measured on the jobs the stock driver sends for shaders of this project's own.
 */
#ifndef _HAKIOS_PVR_SCRATCH_H_
#define _HAKIOS_PVR_SCRATCH_H_

#include <stdint.h>

/* a cluster has this much for its tasks, and a task takes 128 times what an instance has */
#define PVR71_SCRATCH_CLUSTER   0x200000u
#define PVR71_SCRATCH_LEAST     592u            /* the least the stock driver was seen to give an instance */
#define PVR71_SCRATCH_MOST      (PVR71_SCRATCH_CLUSTER / 128u)
/* how many clusters' worth the buffer has */
#define PVR71_SCRATCH_VERTICES  6u
#define PVR71_SCRATCH_FRAGMENTS 48u
#define PVR71_SCRATCH_GROUPS    6u

/* what an instance gets whose shader needs `bytes`; 0: none, or more than there can be */
static inline uint32_t
pvr_scratch(uint32_t bytes)
{
	if (bytes == 0 || bytes > PVR71_SCRATCH_MOST) {
		return 0;
	}
	return bytes < PVR71_SCRATCH_LEAST ? PVR71_SCRATCH_LEAST : (bytes + 15u) & ~15u;
}

/* whether a job can be told that: 0, or what pvr_scratch() gave */
static inline int
pvr_scratch_valid(uint32_t each)
{
	return pvr_scratch(each) == each;
}

/* the two words of a job: how many tasks of a cluster have scratch at once, and how much an instance has */
static inline void
pvr_scratch_words(uint32_t w[2], uint32_t each)
{
	w[0] = each != 0 ? PVR71_SCRATCH_CLUSTER / (128u * each) : 0;
	w[1] = each;
}

#endif /* _HAKIOS_PVR_SCRATCH_H_ */
