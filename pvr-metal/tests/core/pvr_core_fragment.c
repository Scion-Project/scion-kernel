/* SPDX-License-Identifier: MIT-0 */
/* The fragments of a triangle: four pixels next to each other at a time, a task of them after the other. Of a pixel with
 * several samples there is one fragment whose colour all it covers get, or one for each if the program that starts the
 * shader says so. */
#include "pvr_core_parts.h"

#include "hakios.pvr_user.h"
#include "pvr_sim.h"

#include <string.h>

struct pvr_core_fragment {
	uint32_t x, y;                          /* which pixel */
	uint32_t covers;                        /* its samples, a bit each. 0: its neighbours only want to know how things change */
	uint32_t sample;                        /* which it is of, if there is one for each */
	float depth[PVR_CORE_SAMPLES];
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

/* which one it is, and where it is from the pixel's middle; and a place that is covered for sure if any is */
static void
pvr_core_fragment_places(const struct pvr_core_picture *p, struct pvr_sim *sim, const struct pvr_core_fragment *f, bool each)
{
	const uint32_t all = (1u << p->samples) - 1;
	double sum[2] = { 0, 0 }, place[2];
	uint32_t n = 0;

	for (uint32_t i = 0; i < p->samples; i++) {
		if ((f->covers >> i & 1) != 0) {
			pvr_core_sample_place(p->samples, i, place);
			sum[0] += place[0] - 0.5;
			sum[1] += place[1] - 0.5;
			n++;
		}
	}
	for (unsigned i = 0; i < 2; i++) {
		sim->beside[PVR_PLACE_CENTROID][i] = n == 0 || f->covers == all ? 0 : (float)(sum[i] / n);
	}
	if (each) {
		pvr_core_sample_place(p->samples, f->sample, place);
		sim->beside[PVR_PLACE_SAMPLE][0] = (float)(place[0] - 0.5);
		sim->beside[PVR_PLACE_SAMPLE][1] = (float)(place[1] - 0.5);
		/* more than its number is in the register */
		pvr_sim_give(&sim->special[PVR_SPECIAL_SAMPLE], f->sample | 0x5a0u);
	}
}

static void
pvr_core_fragment_start(const struct pvr_core_task *task, struct pvr_sim *sim, struct pvr_core_fragment *f, uint32_t i)
{
	const struct pvr_core_picture *p = task->picture;
	const struct pvr_core_draw *d = task->t->draw;
	const struct pvr_core_job job = { p->job.core, p->pass->fragment_scratch };
	const bool each = d->fragment.each_sample;
	/* what one fragment for a whole pixel finds in the tile, where each sample has something, nobody knows */
	const bool finds = f->x < p->width && f->y < p->height && (each || p->samples == 1) && d->state.side[task->t->back].seen != PVR_CORE_SEEN_OPAQUE;
	const uint32_t *in_tile = finds ? &p->pixel[pvr_core_storage(p, f->x, f->y, f->sample) * p->pixel_words] : NULL;

	pvr_core_instance(&job, sim, &d->fragment, &d->fragment_shared, 0, i);
	pvr_sim_give(&sim->special[PVR_SPECIAL_X], pvr_core_bits((float)f->x + 0.5f));
	pvr_sim_give(&sim->special[PVR_SPECIAL_Y], pvr_core_bits((float)f->y + 0.5f));
	pvr_sim_give(&sim->special[PVR_SPECIAL_FRONT], task->t->back ? 0 : 0x100u);
	pvr_sim_give(&sim->special[PVR_SPECIAL_LAYER], 0);
	pvr_sim_give(&sim->special[PVR_SPECIAL_SAMPLES], f->covers);
	if (p->samples != 1) {
		pvr_core_fragment_places(p, sim, f, each);
	}
	sim->coefficient = (const uint32_t (*)[3])task->t->coefficient;
	sim->coefficients = d->coefficients;
	sim->loose = true;
	/* nothing behind a fragment that covers it may have been coloured: whoever looks at it, or leaves words of it as they
	 * are, finds nothing it knows. A neighbour that is not there itself does see what is in its place in the tile: Core
	 * Animation asks how that changes from one to the next (its masks). Whether the chip has it so is not known */
	for (uint32_t k = 0; k < PVR_CORE_PIXEL_WORDS; k++) {
		f->pixel[k] = finds && k < p->pixel_words ? in_tile[k] : PVR_CORE_UNWRITTEN;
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
	const uint32_t covers = f->covers & (sim->told && (sim->gave & PVR_RESULT_SAMPLES) != 0 ? sim->samples : ~0u);
	float depth = 0;

	if (sim->told && !d->decides) {
		pvr_core_stop("a fragment says whether it is there, and its record says it does not", d->coefficients);
	}
	if (!sim->told && !early) {
		pvr_core_stop("a fragment that never says whether it is there: the core waits for it", d->state.side[0].seen);
	}
	if (covers == 0 || (sim->told && !sim->kept)) {
		return;
	}
	if ((sim->gave & PVR_RESULT_DEPTH) != 0) {
		if (early) {
			pvr_core_stop("a fragment that gives its depth after it was compared", sim->depth);
		}
		depth = pvr_core_float(sim->depth);
		depth = !(depth > 0) ? 0 : depth > 1 ? 1 : depth;
	}
	for (uint32_t i = 0; i < p->samples; i++) {
		const size_t at = pvr_core_storage(p, f->x, f->y, i);
		const bool own = (sim->gave & PVR_RESULT_DEPTH) == 0;

		if ((covers >> i & 1) == 0 || (!early && !pvr_core_seen(p, &d->state, task->t->back, at, own ? f->depth[i] : depth, true))) {
			continue;
		}
		for (uint32_t k = 0; k < p->pixel_words && (sim->colored || opaque); k++) {
			/* one fragment for all samples leaves them a word it has not written; nothing is behind an opaque one */
			if (opaque || p->samples == 1 || d->fragment.each_sample || f->pixel[k] != PVR_CORE_UNWRITTEN) {
				p->pixel[at * p->pixel_words + k] = f->pixel[k];
			}
		}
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
		task->picture->job.core->fragments += task->fragment[i].covers != 0;
	}
	task->n = 0;
}

/* the samples of a pixel a triangle has. The core looks at depths before it starts shaders, where it can */
static uint32_t
pvr_core_covers(const struct pvr_core_task *task, struct pvr_core_fragment *f, bool early)
{
	const struct pvr_core_triangle *t = task->t;
	struct pvr_core_picture *p = task->picture;
	uint32_t covers = 0;

	if (f->x < t->box[0] || f->x >= t->box[2] || f->y < t->box[1] || f->y >= t->box[3]) {
		return 0;
	}
	for (uint32_t i = 0; i < p->samples; i++) {
		double place[2];

		pvr_core_sample_place(p->samples, i, place);
		place[0] += f->x;
		place[1] += f->y;
		if ((t->draw->samples >> i & 1) != 0 && pvr_core_inside(t, place, &f->depth[i]) &&
		    (!early || pvr_core_seen(p, &t->draw->state, t->back, pvr_core_storage(p, f->x, f->y, i), f->depth[i], true))) {
			covers |= 1u << i;
		}
	}
	return covers;
}

/* four pixels, the first of them at even places */
static void
pvr_core_quad(struct pvr_core_task *task, uint32_t left, uint32_t top, bool early)
{
	const uint32_t samples = task->picture->samples, turns = task->t->draw->fragment.each_sample ? samples : 1;
	struct pvr_core_fragment quad[4];
	uint32_t any = 0;

	for (uint32_t i = 0; i < 4; i++) {
		/* of a picture with odd sides a neighbour can be outside of it: it still has a place */
		quad[i] = (struct pvr_core_fragment){ .x = left + (i & 1), .y = top + (i >> 1) };
		quad[i].covers = pvr_core_covers(task, &quad[i], early);
		any |= quad[i].covers;
	}
	for (uint32_t turn = 0; turn < turns; turn++) {
		const uint32_t of = turns == 1 ? ~0u : 1u << turn;

		if ((any & of) == 0) {
			continue;
		}
		for (uint32_t i = 0; i < 4; i++) {
			struct pvr_core_fragment *f = &task->fragment[task->n++];

			*f = quad[i];
			f->covers &= of;
			f->sample = turn;
		}
		if (task->n == PVR_CORE_TASK) {
			pvr_core_task_run(task);
		}
	}
}

void
pvr_core_fragments(struct pvr_core_picture *p, const struct pvr_core_triangle *t)
{
	static struct pvr_core_task task;
	const bool early = pvr_core_early(t);

	if (t->box[0] >= t->box[2] || t->box[1] >= t->box[3]) {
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
