/* SPDX-License-Identifier: MIT-0 */
/* The fragments of a triangle: four pixels next to each other at a time, a task of them after the other. */
#include "pvr_core_parts.h"

#include "hakios.pvr_user.h"
#include "pvr_sim.h"

#include <string.h>

struct pvr_core_fragment {
	uint32_t at;                            /* which pixel */
	bool here;                              /* else its neighbours only want to know how things change from one to the next */
	float depth;
	uint32_t pixel[PVR_CORE_PIXEL_WORDS];
};

struct pvr_core_task {
	struct pvr_core_picture *picture;
	const struct pvr_core_triangle *t;
	struct pvr_core_fragment fragment[PVR_CORE_TASK];
	uint32_t n;
};

/* whether the core decides without the shader, and then it is decided before it runs */
static bool
pvr_core_early(const struct pvr_core_triangle *t)
{
	const uint32_t seen = t->draw->state.side[t->back].seen;

	if (seen != PVR_CORE_SEEN_OPAQUE && seen != PVR_CORE_SEEN_THROUGH && seen != PVR_CORE_SEEN_HOLES && seen != PVR_CORE_SEEN_LATE) {
		pvr_core_stop("a way of being seen that is not known", seen);
	}
	return seen == PVR_CORE_SEEN_OPAQUE || seen == PVR_CORE_SEEN_THROUGH;
}

static void
pvr_core_fragment_start(const struct pvr_core_task *task, struct pvr_sim *sim, struct pvr_core_fragment *f, uint32_t i)
{
	const struct pvr_core_picture *p = task->picture;
	const struct pvr_core_draw *d = task->t->draw;
	const struct pvr_core_job job = { p->job.core, p->pass->fragment_scratch };
	const bool inside = f->at < p->width * p->height;

	pvr_core_instance(&job, sim, &d->fragment, &d->fragment_shared, 0, i);
	pvr_sim_give(&sim->special[PVR_SPECIAL_X], pvr_core_bits((float)(f->at % p->width) + 0.5f));
	pvr_sim_give(&sim->special[PVR_SPECIAL_Y], pvr_core_bits((float)(f->at / p->width) + 0.5f));
	pvr_sim_give(&sim->special[PVR_SPECIAL_FRONT], task->t->back ? 0 : 0x100u);
	pvr_sim_give(&sim->special[PVR_SPECIAL_LAYER], 0);
	pvr_sim_give(&sim->special[PVR_SPECIAL_SAMPLES], f->here);
	sim->coefficient = (const uint32_t (*)[3])task->t->coefficient;
	sim->coefficients = d->coefficients;
	sim->loose = true;
	/* nothing behind a fragment that covers it may have been coloured: whoever looks at it, or leaves words of it as they
	 * are, finds nothing it knows. A neighbour that is not there itself does see what is in its place in the tile: Core
	 * Animation asks how that changes from one to the next (its masks). Whether the chip has it so is not known */
	for (uint32_t k = 0; k < PVR_CORE_PIXEL_WORDS; k++) {
		f->pixel[k] = inside && k < p->pixel_words && d->state.side[task->t->back].seen != PVR_CORE_SEEN_OPAQUE ?
		    p->pixel[(size_t)f->at * p->pixel_words + k] : PVR_CORE_UNWRITTEN;
	}
	sim->pixel = f->pixel;
	sim->pixel_words = p->pixel_words;
}

static void
pvr_core_fragment_end(const struct pvr_core_task *task, const struct pvr_sim *sim, const struct pvr_core_fragment *f, bool early)
{
	struct pvr_core_picture *p = task->picture;
	const struct pvr_core_draw *d = task->t->draw;
	const bool opaque = d->state.side[task->t->back].seen == PVR_CORE_SEEN_OPAQUE;
	float depth = f->depth;

	if (sim->told && !d->decides) {
		pvr_core_stop("a fragment says whether it is there, and its record says it does not", d->coefficients);
	}
	if (!sim->told && !early) {
		pvr_core_stop("a fragment that never says whether it is there: the core waits for it", d->state.side[0].seen);
	}
	if (!f->here || (sim->told && (!sim->kept || ((sim->gave & PVR_RESULT_SAMPLES) != 0 && (sim->samples & 1) == 0)))) {
		return;
	}
	if ((sim->gave & PVR_RESULT_DEPTH) != 0) {
		if (early) {
			pvr_core_stop("a fragment that gives its depth after it was compared", sim->depth);
		}
		depth = pvr_core_float(sim->depth);
		depth = !(depth > 0) ? 0 : depth > 1 ? 1 : depth;
	}
	if (!early && !pvr_core_seen(p, &d->state, task->t->back, f->at, depth, true)) {
		return;
	}
	if (sim->colored || opaque) {
		memcpy(&p->pixel[(size_t)f->at * p->pixel_words], f->pixel, p->pixel_words * sizeof(f->pixel[0]));
	}
}

static void
pvr_core_task_run(struct pvr_core_task *task)
{
	struct pvr_sim *sims = pvr_core_sims(task->picture->job.core, PVR_CORE_TASK);
	const bool early = pvr_core_early(task->t);

	for (uint32_t i = 0; i < task->n; i++) {
		pvr_core_fragment_start(task, &sims[i], &task->fragment[i], i);
	}
	if (task->n != 0) {
		pvr_core_run(sims, task->n, &task->t->draw->fragment);
	}
	for (uint32_t i = 0; i < task->n; i++) {
		pvr_core_fragment_end(task, &sims[i], &task->fragment[i], early);
		task->picture->job.core->fragments += task->fragment[i].here;
	}
	task->n = 0;
}

/* four pixels, the first of them at even places. The core looks at depths before it starts shaders, where it can */
static void
pvr_core_quad(struct pvr_core_task *task, uint32_t left, uint32_t top, bool early)
{
	const struct pvr_core_triangle *t = task->t;
	struct pvr_core_picture *p = task->picture;
	struct pvr_core_fragment *f = &task->fragment[task->n];
	bool any = false;

	for (uint32_t i = 0; i < 4; i++) {
		const uint32_t x = left + (i & 1), y = top + (i >> 1);

		/* of a picture with odd sides a neighbour can be outside of it: it still has a place */
		f[i].at = y * p->width + x;
		f[i].here = x >= t->box[0] && x < t->box[2] && y >= t->box[1] && y < t->box[3] && pvr_core_inside(t, x, y, &f[i].depth) &&
		    (!early || pvr_core_seen(p, &t->draw->state, t->back, f[i].at, f[i].depth, true));
		any |= f[i].here;
	}
	task->n += any ? 4 : 0;
	if (task->n == PVR_CORE_TASK) {
		pvr_core_task_run(task);
	}
}

void
pvr_core_fragments(struct pvr_core_picture *p, const struct pvr_core_triangle *t)
{
	static struct pvr_core_task task;
	const bool early = pvr_core_early(t);

	if ((t->draw->samples & 1) == 0 || t->box[0] >= t->box[2] || t->box[1] >= t->box[3]) {
		return;
	}
	for (uint32_t y = t->box[1] / PVR_CORE_TILE; y <= (t->box[3] - 1) / PVR_CORE_TILE; y++) {
		for (uint32_t x = t->box[0] / PVR_CORE_TILE; x <= (t->box[2] - 1) / PVR_CORE_TILE; x++) {
			p->drawn[y * p->tiles_x + x] = true;
		}
	}
	task.picture = p;
	task.t = t;
	task.n = 0;
	for (uint32_t y = t->box[1] & ~1u; y < t->box[3]; y += 2) {
		for (uint32_t x = t->box[0] & ~1u; x < t->box[2]; x += 2) {
			pvr_core_quad(&task, x, y, early);
		}
	}
	pvr_core_task_run(&task);
}
