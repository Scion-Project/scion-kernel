/* SPDX-License-Identifier: MIT-0 */
/*
 * A compute pass in more than one job. A fence in the list makes a dispatch see what the ones before it stored in buffers,
 * but not in images: this core keeps the texels it has read until the job ends, and nothing in a list has been found that
 * makes it forget them. FreeSilicon's Mesa driver measured it on the same core: four dispatches that each add to an image
 * the one before them wrote got the first one's texels every time, with every fence there is and with a barrier in the
 * shader, and were right in jobs of their own (github.com/freesilicon/mesa, pull requests 163 and 164). So a dispatch that
 * reaches memory an earlier one of its job wrote, and one of the two as an image, begins the next job.
 */
#ifndef PVR_PASS_PARTS_H
#define PVR_PASS_PARTS_H

#include "hakios.pvr_user.h"
#include "mm_gpu.h"

#include <stdbool.h>
#include <stdint.h>

#define PVR_WROTE_MOST  16u     /* pieces of memory a job wrote; what is behind them could be anywhere */

/* what the dispatches of the job that is written now have stored */
struct pvr_wrote {
	struct { uint64_t from, to; bool image; } at[PVR_WROTE_MOST];
	unsigned n;
	bool more, more_images;         /* ... than there is room for; one of those as an image */
};

/* one thing a dispatch reaches */
struct pvr_reach {
	uint64_t gpu, bytes;
	bool image, written;
};

/* whether a dispatch that reaches this could see texels from before it was written */
bool pvr_wrote_stale(const struct pvr_wrote *wrote, const struct pvr_reach *reach);
void pvr_wrote_add(struct pvr_wrote *wrote, const struct pvr_reach *reach);

/* The jobs of a pass before its last. They keep their memory from one use of the pass to the next */
struct pvr_parts {
	struct pvr_user_job *job;
	unsigned n, room;
};
/* false, with the error set: no memory */
bool pvr_parts_add(struct pvr_parts *parts, const struct pvr_user_job *job);

#endif /* PVR_PASS_PARTS_H */
