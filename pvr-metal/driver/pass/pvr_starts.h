/* SPDX-License-Identifier: MIT-0 */
/*
 * The shaders that give each pixel of a tile its first colours (compiler/graphics/pvr_start.h). There is one for each set of
 * targets and what is there first; programs have a handful of those, so each is made when a pass first wants it, and stays.
 */
#ifndef PVR_STARTS_H
#define PVR_STARTS_H

#include <pthread.h>

#include "pvr_pipeline.h"
#include "pvr_start.h"

struct mm_device;
struct pvr_starts_one;

struct pvr_starts {
	pthread_mutex_t lock;
	struct pvr_starts_one *first;
	unsigned made;
};

void pvr_starts_begin(struct pvr_starts *starts);
void pvr_starts_end(struct mm_device *dev);
/* The shader of such a start, until the device goes. NULL, with the error set: there can be none. What is not set in
 * `state` has to be zeros */
const struct pvr_shader *pvr_starts_find(struct mm_device *dev, const struct pvr_start_state *state);

#endif /* PVR_STARTS_H */
