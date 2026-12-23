/* SPDX-License-Identifier: MIT-0 */
/*
 * IOSurfaces: memory that other programs draw in or read, and the display shows. Each program's jobs run beside those of
 * the others, so the kernel is told which job draws a surface, and asked whether somebody else's still does.
 */
#include "pvr_kernel_object.h"

/* Twelve pictures at 120 Hz. Another program's job that takes longer does not hold up everything on the display: its
 * surface is used as it is then, and the next job only looks */
#define PVR_SURFACE_PATIENCE    100000000ull    /* ns */

void
pvr_kernel_surface(void *impl, const struct mm_bo *bo, uint32_t surface)
{
	struct pvr_kernel *k = impl;
	unsigned at;

	pthread_mutex_lock(&k->lock);
	at = pvr_kernel_at(k, bo->gpu);
	if (at < k->n && k->memory[at].gpu <= bo->gpu) {
		k->surfaces += k->memory[at].surface == 0;
		k->memory[at].surface = surface;
	}
	pthread_mutex_unlock(&k->lock);
}

/* The surfaces these ranges reach, one with each call: the one with the lowest ID above `last`. 0: there is no other */
static uint32_t
pvr_kernel_surface_next(struct pvr_kernel *k, const struct pvr_ranges *uses, bool only_written, uint32_t last)
{
	static const struct mm_range all = { .gpu = 0, .size = UINT64_MAX, .written = true };
	const struct mm_range *range = uses->all ? &all : uses->range;
	const unsigned n = uses->all ? 1 : uses->n;
	uint32_t next = 0;

	pthread_mutex_lock(&k->lock);
	for (unsigned i = 0; k->surfaces != 0 && i < n; i++) {
		if (range[i].size == 0 || (only_written && !range[i].written)) {
			continue;
		}
		for (unsigned at = pvr_kernel_at(k, range[i].gpu); at < k->n && k->memory[at].gpu < range[i].gpu + range[i].size; at++) {
			const uint32_t surface = k->memory[at].surface;

			next = surface > last && (next == 0 || surface < next) ? surface : next;
		}
	}
	pthread_mutex_unlock(&k->lock);
	return next;
}

void
pvr_kernel_surfaces_before(void *impl, const struct pvr_ranges *uses)
{
	struct pvr_kernel *k = impl;
	struct pvr_user_drawn drawn = { 0 };

	/* in most frames nobody does, and this is all there is to it */
	if (__atomic_load_n(&k->status->drawing, __ATOMIC_ACQUIRE) == 0) {
		return;
	}
	while ((drawn.surface = pvr_kernel_surface_next(k, uses, false, drawn.surface)) != 0) {
		const bool late = drawn.surface == __atomic_load_n(&k->late, __ATOMIC_RELAXED);

		drawn.ns = late ? 0 : PVR_SURFACE_PATIENCE;
		if (!pvr_kernel_call(k, PVR_USER_DRAWN, &drawn, sizeof(drawn), "to say whether a surface is drawn")) {
			return;
		}
		if (late != (drawn.state == PVR_USER_NOT_YET)) {
			__atomic_store_n(&k->late, late ? 0 : drawn.surface, __ATOMIC_RELAXED);
		}
	}
}

/* the job is on its way whatever the kernel answers here */
void
pvr_kernel_surfaces_behind(void *impl, const struct pvr_ranges *uses, uint64_t job)
{
	struct pvr_user_written written = { .job = job };
	struct pvr_kernel *k = impl;

	while ((written.surface = pvr_kernel_surface_next(k, uses, true, written.surface)) != 0) {
		(void)pvr_kernel_call(k, PVR_USER_WRITTEN, &written, sizeof(written), "to hold back a surface");
	}
}
