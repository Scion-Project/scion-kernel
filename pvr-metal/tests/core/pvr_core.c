/* SPDX-License-Identifier: MIT-0 */
/* The jobs of a GPU of the test's own memory, each run when it is handed over. */
#include "pvr_core_parts.h"

#include "../pvr_fake_memory.h"
#include "hakios.pvr_user.h"
#include "pvr_fake.h"

#include <stdlib.h>
#include <string.h>

static void
pvr_core_picture(struct pvr_core *core, const struct pvr_user_pass *pass)
{
	struct pvr_core_picture p = { .job = { core, pass->vertex_scratch }, .pass = pass, .width = pass->width, .height = pass->height,
		.pixel_words = pass->pixel_words, .tiles_x = (pass->width + PVR_CORE_TILE - 1) / PVR_CORE_TILE,
		.tiles_y = (pass->height + PVR_CORE_TILE - 1) / PVR_CORE_TILE };

	if (pass->samples_log2 != 0) {
		pvr_core_stop("not here: several samples a pixel", pass->samples_log2);
	}
	if (p.width == 0 || p.height == 0 || p.pixel_words > PVR_CORE_PIXEL_WORDS) {
		pvr_core_stop("a picture that cannot be", p.pixel_words);
	}
	pvr_core_tiles_begin(&p);
	pvr_core_depth_begin(&p);
	pvr_core_list(&p, pass->root, pvr_core_draw);
	pvr_core_depth_end(&p);
	pvr_core_tiles_end(&p);
	core->pictures++;
}

static void
pvr_core_job(struct pvr_fake *fake, const struct pvr_user_job *job, void *context)
{
	struct pvr_core *core = context;

	/* what reads the lists looks for memory in here */
	pvr_fake_memory(fake);
	if (job->queue == PVR_USER_PICTURES) {
		pvr_core_picture(core, &job->pass);
	} else {
		struct pvr_core_job grid = { core, job->grid.scratch };

		pvr_core_grid_list(&grid, job->grid.list, core->parts, pvr_core_dispatch);
	}
}

void
pvr_core_begin(struct pvr_core *core, struct pvr_fake *fake, const struct pvr_grid_parts *parts)
{
	memset(core, 0, sizeof(*core));
	core->fake = fake;
	core->parts = parts;
	fake->context = core;
	fake->run = pvr_core_job;
}

void
pvr_core_end(struct pvr_core *core)
{
	core->fake->run = NULL;
	core->fake->context = NULL;
	free(core->sims);
	core->sims = NULL;
	core->n_sims = 0;
}
