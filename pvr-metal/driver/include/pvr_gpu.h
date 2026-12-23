/* SPDX-License-Identifier: MIT-0 */
/*
 * The GPU underneath the driver: on the phone the kernel's service (hakios.pvr_user.h), in tests memory of the process's own.
 * native-metal knows the first half of it; memory for anything but buffers and images comes from the second.
 */
#ifndef PVR_GPU_H
#define PVR_GPU_H

#include "hakios.pvr_user.h"
#include "mm_gpu.h"
#include "pvr_hazards.h"

/* `impl` is always the struct pvr_gpu itself, with whatever is behind it */
struct pvr_gpu_ops {
	/* memory the CPU writes and the GPU reads and writes, zeros, given back with mm_gpu_ops' bo_free */
	bool (*heap_new)(void *impl, enum pvr_user_heap heap, uint64_t size, const char *name, struct mm_bo *out);
	/* the kernel takes a job: its number is in it, else false and the error is set */
	bool (*kick)(void *impl, struct pvr_user_job *job);
	/* Other programs and the display see IOSurfaces too. Before a job goes that uses these: nobody else draws what it
	 * reaches any more. Behind its kick: what it writes is not to be seen before it is through. NULL: there are no others */
	void (*surfaces_before)(void *impl, const struct pvr_ranges *uses);
	void (*surfaces_behind)(void *impl, const struct pvr_ranges *uses, uint64_t job);
	/* for one job, by its number; *state is an enum pvr_user_state. False: the kernel did not answer */
	bool (*wait)(void *impl, uint64_t job, uint64_t ns, uint32_t *state);
	/* without a call into the kernel: the place of the last job that is over, and how many have failed so far */
	uint64_t (*over)(void *impl, enum pvr_user_queue queue);
	uint64_t (*failures)(void *impl);
	void (*stats)(void *impl, struct mm_gpu_stats *out);
	void (*close)(void *impl);
};

struct pvr_gpu {
	struct mm_gpu gpu;              /* first: a pointer to it is one to the whole. Its submit and wait are gpu/pvr_submit.h's */
	const struct pvr_gpu_ops *ops;
	struct pvr_hazards hazards;
};

static inline struct pvr_gpu *
pvr_gpu(struct mm_gpu *gpu)
{
	return (struct pvr_gpu *)gpu;
}

#endif /* PVR_GPU_H */
