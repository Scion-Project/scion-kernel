/* SPDX-License-Identifier: MIT-0 */
/*
 * The GPU underneath the driver: on the phone the kernel's service (hakios.pvr_user.h), in tests memory of the process's own.
 * native-metal knows the first half of it; memory for anything but buffers and images comes from the second.
 */
#ifndef PVR_GPU_H
#define PVR_GPU_H

#include "hakios.pvr_user.h"
#include "mm_gpu.h"

struct pvr_gpu_ops {
	/* memory the CPU writes and the GPU reads and writes, zeros, given back with mm_gpu_ops' bo_free */
	bool (*heap_new)(void *impl, enum pvr_user_heap heap, uint64_t size, const char *name, struct mm_bo *out);
	/* the jobs that are through, without a call into the kernel */
	uint64_t (*over)(void *impl, enum pvr_user_queue queue);
	void (*stats)(void *impl, struct mm_gpu_stats *out);
	void (*close)(void *impl);
};

struct pvr_gpu {
	struct mm_gpu gpu;              /* first: a pointer to it is one to the whole. submit() takes a struct pvr_work * (gpu/pvr_order.h) as vtc_jc */
	const struct pvr_gpu_ops *ops;
};

static inline struct pvr_gpu *
pvr_gpu(struct mm_gpu *gpu)
{
	return (struct pvr_gpu *)gpu;
}

#endif /* PVR_GPU_H */
