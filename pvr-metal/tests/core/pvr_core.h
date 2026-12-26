/* SPDX-License-Identifier: MIT-0 */
/*
 * A PowerVR 71.x core that draws, in software: it takes the jobs the driver gives the tests' GPU (driver/gpu/pvr_fake.h),
 * reads command lists, state blocks, small programs and shaders out of that GPU's memory as the core does, and leaves the
 * picture there. Shaders run on compiler/sim. Nothing of the driver's own structures is looked at: what is not in memory
 * or in the job, or is wrong there, is missing in the picture.
 *
 * It is as strict as the simulator of shaders. What a chip would hang on, or what is not known, ends the process with a
 * sentence; so does what a chip can do and this cannot yet ("not here: ...").
 *
 * Triangles and points, one sample a pixel or up to eight. Where a triangle's edge goes through a sample, and how its corners
 * are rounded, is only the chip's to say.
 */
#ifndef PVR_CORE_H
#define PVR_CORE_H

#include <stdbool.h>
#include <stdint.h>

struct pvr_fake;
struct pvr_grid_parts;
struct pvr_sim;

struct pvr_core {
	struct pvr_fake *fake;
	const struct pvr_grid_parts *parts;     /* of the device: what fences in its compute lists look like */
	/* what there was so far */
	uint64_t pictures, draws, vertices, primitives, fragments, dispatches, groups;
	/* after so many draws a picture is put aside, as when the core has no room for more, and goes on from memory. 0: never */
	uint64_t aside_each;
	uint64_t aside;                         /* how often that was */
	/* what shaders did that Metal leaves open (pvr_sim.h), and whether they may: with the tests' own nobody does */
	uint32_t open;
	bool may;
	/* its own */
	struct pvr_sim *sims;
	unsigned n_sims;
};

/* from now on this core runs every job of `fake`. pvr_core_end(): none does again */
void pvr_core_begin(struct pvr_core *core, struct pvr_fake *fake, const struct pvr_grid_parts *parts);
void pvr_core_end(struct pvr_core *core);

#endif /* PVR_CORE_H */
