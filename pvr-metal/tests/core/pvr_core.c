/* SPDX-License-Identifier: MIT-0 */
/* The jobs of a GPU of the test's own memory, each run when it is handed over. */
#include "pvr_core_parts.h"

#include "../pvr_fake_memory.h"
#include "hakios.pvr_user.h"
#include "pvr_fake.h"

#include <stdlib.h>
#include <string.h>

/* what the core does when its lists are full: what there is of the picture is drawn and all of it stored, in every tile, and
 * what comes then begins with that (hakios.pvr_pass.h, pvr_pass_fragment_spill()) */
static void
pvr_core_put_aside(struct pvr_core_picture *p)
{
	const uint32_t flags = p->pass->flags;
	const bool depth = (flags & PVR_USER_DEPTH) != 0, stencil = (flags & PVR_USER_STENCIL) != 0;

	pvr_core_depth_move(p, depth, stencil, true, true);
	pvr_core_tiles_store(p, &p->pass->spill, true);
	pvr_core_tiles_start(p, &p->pass->again);
	/* nothing else of it is still in the core */
	memset(p->depth, 0x5a, pvr_core_storage(p, 0, p->height, 0) * sizeof(p->depth[0]));
	memset(p->stencil, 0x5a, pvr_core_storage(p, 0, p->height, 0));
	pvr_core_depth_move(p, depth, stencil, false, true);
	p->job.core->aside++;
}

static void
pvr_core_picture_draw(struct pvr_core_picture *p, const struct pvr_core_draw *draw)
{
	const uint64_t each = p->job.core->aside_each;

	if (each != 0 && p->draws != 0 && p->draws % each == 0) {
		pvr_core_put_aside(p);
	}
	p->draws++;
	pvr_core_draw(p, draw);
}

static void
pvr_core_picture(struct pvr_core *core, const struct pvr_user_pass *pass)
{
	struct pvr_core_picture p = { .job = { core, pass->vertex_scratch }, .pass = pass, .width = pass->width, .height = pass->height,
		.samples = 1u << (pass->samples_log2 & 3), .pixel_words = pass->pixel_words, .tiles_x = (pass->width + PVR_CORE_TILE - 1) / PVR_CORE_TILE,
		.tiles_y = (pass->height + PVR_CORE_TILE - 1) / PVR_CORE_TILE };

	const bool all = (pass->flags & PVR_USER_EVERYWHERE) != 0;
	size_t n;

	if (p.width == 0 || p.height == 0 || p.pixel_words > PVR_CORE_PIXEL_WORDS || pass->samples_log2 > 3) {
		pvr_core_stop("a picture that cannot be", p.pixel_words);
	}
	n = pvr_core_storage(&p, 0, p.height, 0);
	p.pixel = malloc(n * p.pixel_words * sizeof(p.pixel[0]) + 1);
	p.depth = malloc(n * sizeof(p.depth[0]));
	p.stencil = malloc(n);
	p.drawn = malloc((size_t)p.tiles_x * p.tiles_y * sizeof(p.drawn[0]));
	if (p.pixel == NULL || p.depth == NULL || p.stencil == NULL || p.drawn == NULL) {
		pvr_core_stop("no memory for a picture", n);
	}
	pvr_core_tiles_start(&p, &pass->background);
	pvr_core_depth_clear(&p);
	pvr_core_depth_move(&p, (pass->flags & PVR_USER_DEPTH_LOADS) != 0, (pass->flags & PVR_USER_STENCIL_LOADS) != 0, false, true);
	pvr_core_list(&p, pass->root, pvr_core_picture_draw);
	pvr_core_depth_move(&p, (pass->flags & PVR_USER_DEPTH_STORES) != 0, (pass->flags & PVR_USER_STENCIL_STORES) != 0, true, all);
	pvr_core_tiles_store(&p, &pass->end, all);
	free(p.pixel);
	free(p.depth);
	free(p.stencil);
	free(p.drawn);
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
