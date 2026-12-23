/* SPDX-License-Identifier: MIT-0 */
/* What the files of driver/kernel share: the connection, and the memory it has by address. */
#ifndef PVR_KERNEL_OBJECT_H
#define PVR_KERNEL_OBJECT_H

#include <pthread.h>

#include "pvr_gpu.h"
#include "pvr_service.h"

struct pvr_kernel_memory {
	uint64_t gpu, size;
	void *cpu;                      /* our mapping; NULL: the caller's own pages */
	uint32_t handle;
	uint32_t surface;               /* the IOSurface it is, by its ID. 0: none */
	unsigned kind;                  /* MM_BO_KIND_ */
};

struct pvr_kernel {
	struct pvr_gpu gpu;
	struct pvr_service service;
	const struct pvr_user_status *status;
	uint64_t page;                  /* bytes */
	uint32_t late;                  /* a surface somebody else took too long to draw. 0: none */
	pthread_mutex_t lock;           /* of what follows */
	struct pvr_kernel_memory *memory;       /* by address */
	unsigned n, room;
	unsigned surfaces;              /* how much of it is a surface's */
	struct mm_gpu_stats stats;
};

/* false: the kernel refused; the error says `what` */
bool pvr_kernel_call(struct pvr_kernel *k, enum pvr_user_call call, void *arg, size_t bytes, const char *what);
/* the first piece of memory that ends behind `gpu`, or k->n. The lock is held */
unsigned pvr_kernel_at(const struct pvr_kernel *k, uint64_t gpu);

/* -- pvr_kernel_surfaces.c: mm_gpu_ops' and pvr_gpu_ops' functions for IOSurfaces -- */

void pvr_kernel_surface(void *impl, const struct mm_bo *bo, uint32_t surface);
void pvr_kernel_surfaces_before(void *impl, const struct pvr_ranges *uses);
void pvr_kernel_surfaces_behind(void *impl, const struct pvr_ranges *uses, uint64_t job);

#endif /* PVR_KERNEL_OBJECT_H */
