/* SPDX-License-Identifier: MIT-0 */
/*
 * From the command lists to what the rest of the core works with. The lists are read by the same code that the tests of
 * the driver read them with (pvr_stream_walk.c). This file sees the kernel's words, the others see the compiler's: some names
 * mean one thing there and another here.
 */
#include "pvr_core_parts.h"

#include "../pvr_stream_test.h"

#define PVR_CORE_OUT(in)        ((in) & 7u)             /* what an instruction of a small program does */
#define PVR_CORE_DATA(in)       (((in) >> 3 & 0xffu) * 2u)
#define PVR_CORE_WITH(in)       ((in) >> 11 & 0xffu)
#define PVR_CORE_OVER(in)       (((in) >> 26 & 1u) != 0)
#define PVR_CORE_BEFORE         4u                      /* words the core puts in front of a vertex program's data */

/* -- small programs -- */

static void
pvr_core_shared(struct pvr_core_shared *to, const struct registers *from)
{
	to->n = from->n;
	memcpy(to->word, from->word, sizeof(to->word));
	memcpy(to->there, from->there, sizeof(to->there));
}

void
pvr_core_loads(struct pvr_core_shared *shared, uint32_t registers, uint32_t code, uint32_t data, uint32_t data_words)
{
	struct registers r;

	memset(&r, 0, sizeof(r));
	r.n = registers;
	if (registers != 0) {
		walk_loads(&r, code, data, data_words);
	}
	pvr_core_shared(shared, &r);
}

struct pvr_core_shader
pvr_core_launch(struct pvr_core *core, uint32_t offset)
{
	const uint32_t *w = memory_in(PVR_ROOM_PROGRAMS, offset, 9);
	const uint32_t in = w[8];

	if (PVR_CORE_OUT(in) != 2 || PVR_CORE_DATA(in) != 0 || !PVR_CORE_OVER(in) || w[PVR_CORE_WITH(in)] != 0) {
		pvr_core_stop("a fragment that is not started", offset);
	}
	return pvr_core_shader(core, w[0], w[1]);
}

/* a vertex: its number and its instance's go to inputs 0 and 1, then the draw's first ones, if they are asked for, to 2 and 3 */
static void
pvr_core_vertex_program(struct pvr_core *core, struct pvr_core_draw *d, const struct seen *seen)
{
	const uint32_t *w = memory_in(PVR_ROOM_PROGRAMS, seen->vertex_data, seen->vertex_data_words - PVR_CORE_BEFORE);
	bool numbers = false;

	d->bases = false;
	for (uint32_t i = 0;; i++) {
		const uint32_t in = *memory_in(PVR_ROOM_PROGRAMS, seen->vertex_code + i * 4, 1);
		const uint32_t data = PVR_CORE_DATA(in), with = PVR_CORE_WITH(in);
		const uint32_t inputs = with >= PVR_CORE_BEFORE ? w[with - PVR_CORE_BEFORE] & 0x7fffffffu : 0;

		if (PVR_CORE_OUT(in) == 2) {
			if (!numbers || !PVR_CORE_OVER(in) || data < PVR_CORE_BEFORE) {
				pvr_core_stop("a vertex that is not started", seen->vertex_code);
			}
			d->vertex = pvr_core_shader(core, w[data - PVR_CORE_BEFORE], w[data - PVR_CORE_BEFORE + 1]);
			break;
		}
		if (PVR_CORE_OUT(in) != 1) {
			pvr_core_stop("a vertex program that is not known", in);
		}
		if (data == 192 && inputs == (3u | 1u << 6)) {
			numbers = true;
		} else if (data == 0 && inputs == (3u << 2 | 1u << 10)) {
			d->bases = true;
		} else {
			pvr_core_stop("inputs of a vertex that are not known", inputs);
		}
	}
	if (seen->inputs != (d->bases ? 4u : 2u)) {
		pvr_core_stop("a vertex given another number of inputs than it has room for", seen->inputs);
	}
}

/* -- draws -- */

struct pvr_core_walk {
	struct pvr_core_picture *picture;
	pvr_core_draws *each;
};

static enum pvr_core_primitive
pvr_core_primitive(uint32_t shape)
{
	switch (shape) {
	case 0x80: return PVR_CORE_POINTS;
	case 0x80080: return PVR_CORE_LINES;
	case 0x100080: return PVR_CORE_LINE_STRIP;
	case 0x200080: return PVR_CORE_TRIANGLES;
	case 0x280080: return PVR_CORE_TRIANGLE_STRIP;
	default: pvr_core_stop("primitives that are not known", shape);
	}
}

static void
pvr_core_draw_numbers(struct pvr_core_draw *d, const struct seen *seen)
{
	d->primitive = pvr_core_primitive(seen->shape);
	d->restarts = (seen->restart & 0xff800000u) != 0;
	d->indexed = seen->indexed;
	d->wide = seen->wide;
	d->indices = seen->indices;
	d->index_bytes = seen->index_bytes;
	d->count = seen->numbers[0];
	d->instances = seen->numbers[1];
	d->first = seen->numbers[2];
	d->base = seen->indexed ? (int32_t)seen->numbers[3] : 0;
	d->first_instance = seen->numbers[seen->indexed ? 4 : 3];
	if (d->state.numbered != ((seen->restart & 0x100u) != 0)) {
		pvr_core_stop("primitives are numbered for the list and not for the state, or the other way round", seen->restart);
	}
}

static void
pvr_core_draw_fragment(struct pvr_core *core, struct pvr_core_draw *d, const struct seen *seen)
{
	const uint32_t *record = seen->record;

	d->fragment = pvr_core_launch(core, (record[0] & 0x7fffffffu) << 4);
	pvr_core_shared(&d->fragment_shared, &seen->fragment);
	d->decides = (record[2] & 0x200u) != 0;
	d->coefficients = (record[2] >> 10 & 0xfffu) * 4u;
	d->iterate_words = (record[2] >> 22 & 0x1fu) * 4u;
	/* the code is behind the data: up to a step for every two words of it */
	d->iterate = d->iterate_words != 0 ? memory_in(PVR_ROOM_PROGRAMS, record[3], d->iterate_words + 1) : NULL;
}

static void
pvr_core_draw_seen(const struct seen *seen, uint32_t n, void *with)
{
	const struct pvr_core_walk *walk = with;
	struct pvr_core *core = walk->picture->job.core;
	static struct pvr_core_draw d;

	(void)n;
	memset(&d, 0, sizeof(d));
	if (!pvr_core_state(&d.state, seen->state, seen->state_words)) {
		pvr_core_stop("a state block that is not known", seen->state[0]);
	}
	if (d.state.outputs != seen->outputs) {
		pvr_core_stop("a vertex gives another number of words than its state says", seen->outputs);
	}
	for (uint32_t i = 0; i < 2; i++) {
		d.scissor[i] = seen->scissor[i] & 0xffff;
		d.scissor[2 + i] = seen->scissor[i] >> 16;
		d.viewport[i] = seen->viewport[i] & 0xffff;
		d.viewport[2 + i] = seen->viewport[i] >> 16;
	}
	for (uint32_t i = 0; i < 3; i++) {
		d.bias[i] = pvr_core_float(seen->bias[i]);
	}
	d.samples = seen->samples;
	pvr_core_vertex_program(core, &d, seen);
	pvr_core_shared(&d.vertex_shared, &seen->vertex);
	pvr_core_draw_numbers(&d, seen);
	pvr_core_draw_fragment(core, &d, seen);
	core->draws++;
	walk->each(walk->picture, &d);
}

void
pvr_core_list(struct pvr_core_picture *picture, uint64_t root, pvr_core_draws *each)
{
	struct pvr_core_walk walk = { picture, each };

	walk_draws(root, picture->tiles_x, picture->tiles_y, pvr_core_draw_seen, &walk);
}

/* -- dispatches -- */

struct pvr_core_grids {
	struct pvr_core_job *job;
	pvr_core_dispatches *each;
	struct pvr_core_shared shared;          /* stays for the dispatches behind it */
};

static void
pvr_core_grid_seen(const struct seen_dispatch *seen, uint32_t n, void *with)
{
	struct pvr_core_grids *grids = with;
	struct pvr_core *core = grids->job->core;
	static struct pvr_core_dispatch d;

	(void)n;
	if (seen->shared_blocks != 0) {
		pvr_core_shared(&grids->shared, &seen->shared);
	}
	memset(&d, 0, sizeof(d));
	memcpy(d.groups, seen->groups, sizeof(d.groups));
	memcpy(d.size, seen->size, sizeof(d.size));
	d.shared = grids->shared;
	d.shader = pvr_core_shader(core, seen->shader >> 2, seen->temps_high);
	d.shader.meets = seen->meets;
	d.setup = pvr_core_shader(core, seen->setup >> 2, seen->setup_temps_high);
	d.ids = seen->ids;
	d.own = seen->own;
	core->dispatches++;
	grids->each(grids->job, &d);
}

void
pvr_core_grid_list(struct pvr_core_job *job, uint64_t list, const struct pvr_grid_parts *parts, pvr_core_dispatches *each)
{
	static struct pvr_core_grids grids;
	uint32_t fences;

	memset(&grids, 0, sizeof(grids));
	grids.job = job;
	grids.each = each;
	walk_grid(list, parts, pvr_core_grid_seen, &grids, &fences);
}
