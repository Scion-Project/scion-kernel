/* SPDX-License-Identifier: MIT-0 */
/* A draw: its vertices, a task after the other, and the points and triangles they make. */
#include "pvr_core_parts.h"

#include "pvr_fake.h"
#include "pvr_sim.h"

#include <stdlib.h>
#include <string.h>

#define PVR_CORE_VERTICES_MOST  (1u << 22)

/* which vertex the draw's n-th is. false: the index that is none */
static bool
pvr_core_index(struct pvr_core *core, const struct pvr_core_draw *d, uint32_t n, uint32_t *vertex)
{
	const uint32_t bytes = d->wide ? 4 : 2;
	const uint64_t offset = ((uint64_t)d->first + n) * bytes;
	const void *at;
	uint16_t half;
	uint32_t index = 0;

	if (!d->indexed) {
		*vertex = d->first + n;
		return true;
	}
	/* behind the end of the buffer the core reads zeros */
	if (offset + bytes <= d->index_bytes) {
		if ((at = pvr_fake_at(core->fake, d->indices + offset, bytes)) == NULL) {
			pvr_core_stop("indices where there is no memory", d->indices + offset);
		}
		memcpy(d->wide ? (void *)&index : &half, at, bytes);
		index = d->wide ? index : half;
	}
	*vertex = index + (uint32_t)d->base;
	return !d->restarts || index != (d->wide ? 0xffffffffu : 0xffffu);
}

static void
pvr_core_vertices(struct pvr_core_picture *p, const struct pvr_core_draw *d, uint32_t instance, uint32_t *result)
{
	struct pvr_sim *sims = pvr_core_sims(p->job.core, PVR_CORE_TASK);

	for (uint32_t done = 0; done < d->count; done += PVR_CORE_TASK) {
		const uint32_t n = d->count - done < PVR_CORE_TASK ? d->count - done : PVR_CORE_TASK;

		for (uint32_t i = 0; i < n; i++) {
			uint32_t vertex;

			/* the index that is none has no vertex: any will do, nobody looks at it */
			vertex = pvr_core_index(p->job.core, d, done + i, &vertex) ? vertex : d->first;
			pvr_core_instance(&p->job, &sims[i], &d->vertex, &d->vertex_shared, 0, i);
			pvr_sim_give(&sims[i].input[0], vertex);
			pvr_sim_give(&sims[i].input[1], d->first_instance + instance);
			if (d->bases) {
				pvr_sim_give(&sims[i].input[2], d->indexed ? (uint32_t)d->base : d->first);
				pvr_sim_give(&sims[i].input[3], d->first_instance);
			}
		}
		pvr_core_run(sims, n, &d->vertex);
		for (uint32_t i = 0; i < n; i++) {
			if (sims[i].results != d->state.outputs || !sims[i].last) {
				pvr_core_stop("a vertex gave another number of words than its state says", sims[i].results);
			}
			memcpy(result + (size_t)(done + i) * d->state.outputs, sims[i].result, d->state.outputs * sizeof(result[0]));
		}
	}
	p->job.core->vertices += d->count;
}

static void
pvr_core_one(struct pvr_core_picture *p, const struct pvr_core_draw *d, uint32_t number, const uint32_t *corner[3])
{
	static uint32_t coefficient[4u * 0x1000u][3];
	struct pvr_core_triangle t = { .draw = d, .number = number, .coefficient = coefficient };

	p->job.core->primitives++;
	if (d->primitive == PVR_CORE_POINTS ? pvr_core_point(&t, p, corner[0]) :
	    d->primitive <= PVR_CORE_LINE_STRIP ? pvr_core_line(&t, p, corner) : pvr_core_triangle(&t, p, corner)) {
		pvr_core_fragments(p, &t);
	}
}

/* the vertices of an instance between two restarts, or all of them */
static uint32_t
pvr_core_run_of(struct pvr_core_picture *p, const struct pvr_core_draw *d, const uint32_t *result, uint32_t n, uint32_t number)
{
	const uint32_t corners = d->primitive == PVR_CORE_POINTS ? 1 : d->primitive <= PVR_CORE_LINE_STRIP ? 2 : 3;
	const uint32_t step = d->primitive == PVR_CORE_TRIANGLE_STRIP || d->primitive == PVR_CORE_LINE_STRIP ? 1 : corners;

	for (uint32_t i = 0; i + corners <= n; i += step) {
		const uint32_t *corner[3];

		for (uint32_t k = 0; k < corners; k++) {
			/* every other triangle of a strip goes the other way round, its first corner staying the first */
			const uint32_t which = step == 1 && corners == 3 && (i & 1) != 0 && k != 0 ? 3 - k : k;

			corner[k] = result + (size_t)(i + which) * d->state.outputs;
		}
		pvr_core_one(p, d, number++, corner);
	}
	return number;
}

void
pvr_core_draw(struct pvr_core_picture *p, const struct pvr_core_draw *d)
{
	const uint32_t shape = d->primitive == PVR_CORE_POINTS ? 4 : d->primitive <= PVR_CORE_LINE_STRIP ? 1 : 0;
	uint32_t *result;

	if (d->state.side[0].shape != shape || d->state.side[1].shape != shape) {
		pvr_core_stop("a state for another shape than the draw's", d->primitive);
	}
	if (d->state.outputs > PVR_SIM_RESULTS || d->count > PVR_CORE_VERTICES_MOST) {
		pvr_core_stop("more than a draw can have", d->count);
	}
	result = malloc((size_t)d->count * d->state.outputs * sizeof(result[0]) + 1);
	if (result == NULL) {
		pvr_core_stop("no memory for vertices", d->count);
	}
	for (uint32_t instance = 0; instance < d->instances; instance++) {
		uint32_t start = 0, number = 0, vertex;

		pvr_core_vertices(p, d, instance, result);
		for (uint32_t i = 0; i < d->count && d->restarts; i++) {
			if (!pvr_core_index(p->job.core, d, i, &vertex)) {
				number = pvr_core_run_of(p, d, result + (size_t)start * d->state.outputs, i - start, number);
				start = i + 1;
			}
		}
		pvr_core_run_of(p, d, result + (size_t)start * d->state.outputs, d->count - start, number);
	}
	free(result);
}
