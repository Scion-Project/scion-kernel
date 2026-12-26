/* SPDX-License-Identifier: MIT-0 */
/*
 * Which pixels a triangle or a point has (a line: pvr_core_line.c). The corners are taken as they are, before the division by w (Olano and Greer,
 * "Triangle scan conversion using 2D homogeneous coordinates"): so nothing has to be cut off at the eye, and what a corner
 * counts at a pixel, over w there, is a plane.
 */
#include "pvr_core_parts.h"

#include "hakios.pvr_pass.h"

#include <math.h>
#include <string.h>

#define PVR_CORE_NEAR_EDGE      1e-6    /* pixels: this near to an edge a place is on it */
/* Corners are at whole steps of so much of a pixel. Apple's M1 has 256, seen on particles that turn; Mesa says 256 of the larger PowerVR
 * cores and 16 of the smallest */
#define PVR_CORE_STEPS          256.0

/* corner[i] is (x * w, y * w, w) in pixels; the inverse, a column a corner. The sign says which way round they go: with
 * y down, above zero is clockwise as it is seen */
static double
pvr_core_edges(struct pvr_core_plane edge[3], const double c[3][3])
{
	double determinant = 0;

	for (unsigned i = 0; i < 3; i++) {
		const double *p = c[(i + 1) % 3], *q = c[(i + 2) % 3];

		edge[i] = (struct pvr_core_plane){ p[1] * q[2] - p[2] * q[1], p[2] * q[0] - p[0] * q[2], p[0] * q[1] - p[1] * q[0] };
	}
	determinant = c[0][0] * edge[0].x + c[0][1] * edge[0].y + c[0][2] * edge[0].at;
	for (unsigned i = 0; i < 3 && determinant != 0; i++) {
		edge[i].x /= determinant;
		edge[i].y /= determinant;
		edge[i].at /= determinant;
	}
	return determinant;
}

/* a plane from its values at the corners, each over its w already */
struct pvr_core_plane
pvr_core_blend(const struct pvr_core_plane edge[3], double a, double b, double c)
{
	return (struct pvr_core_plane){ a * edge[0].x + b * edge[1].x + c * edge[2].x, a * edge[0].y + b * edge[1].y + c * edge[2].y,
		a * edge[0].at + b * edge[1].at + c * edge[2].at };
}

static double
pvr_core_at(const struct pvr_core_plane *p, const double place[2])
{
	return p->x * place[0] + p->y * place[1] + p->at;
}

static uint32_t
pvr_core_most(uint32_t a, uint32_t b)
{
	return a > b ? a : b;
}

static uint32_t
pvr_core_least(uint32_t a, uint32_t b)
{
	return a < b ? a : b;
}

/* the rectangles nothing is drawn outside of. The tiles are the state's, the last one with */
void
pvr_core_rectangles(struct pvr_core_triangle *t, const struct pvr_core_picture *p)
{
	const struct pvr_core_draw *d = t->draw;
	const uint32_t size[2] = { p->width, p->height };

	for (unsigned i = 0; i < 2; i++) {
		t->box[i] = pvr_core_most(pvr_core_most(d->scissor[i], d->viewport[i]), d->state.tile[i] * PVR_CORE_TILE);
		t->box[2 + i] = pvr_core_least(pvr_core_least(d->scissor[2 + i], d->viewport[2 + i]),
		    pvr_core_least((d->state.tile[2 + i] + 1) * PVR_CORE_TILE, size[i]));
	}
}

/* the first pixel whose middle is at or behind `at` */
static uint32_t
pvr_core_from(double at, uint32_t low, uint32_t high)
{
	const double first = ceil(at - 0.5);

	return !(first > low) ? low : first > high ? high : (uint32_t)first;
}

/* a box around corners that are all in front of the eye; else any pixel could be in it */
void
pvr_core_around(struct pvr_core_triangle *t, const double c[3][3])
{
	double low[2] = { INFINITY, INFINITY }, high[2] = { -INFINITY, -INFINITY };

	for (unsigned i = 0; i < 3; i++) {
		if (!(c[i][2] > 0)) {
			return;
		}
		for (unsigned k = 0; k < 2; k++) {
			low[k] = fmin(low[k], c[i][k] / c[i][2]);
			high[k] = fmax(high[k], c[i][k] / c[i][2]);
		}
	}
	for (unsigned k = 0; k < 2; k++) {
		const uint32_t from = t->box[k], to = t->box[2 + k];

		if (from < to) {
			t->box[k] = pvr_core_from(low[k] - 1, from, to);
			t->box[2 + k] = pvr_core_from(high[k] + 1, from, to);
		}
	}
}

void
pvr_core_bias(struct pvr_core_triangle *t, const struct pvr_core_picture *p, double most)
{
	const float *b = t->draw->bias;
	double by = b[0] * pvr_core_depth_step(p, most) + b[1] * fmax(fabs(t->depth.x), fabs(t->depth.y));

	if (b[2] > 0) {
		by = fmin(by, b[2]);
	} else if (b[2] < 0) {
		by = fmax(by, b[2]);
	}
	t->depth.at += by;
}

/* the words of the clip distances are a vertex's last */
void
pvr_core_clips(struct pvr_core_triangle *t, const uint32_t *corner[3])
{
	const struct pvr_core_state *s = &t->draw->state;

	t->clips = (uint32_t)__builtin_popcount(s->clips);
	for (uint32_t i = 0; i < t->clips; i++) {
		const uint32_t at = s->outputs - t->clips + i;

		t->clip[i] = pvr_core_blend(t->edge, pvr_core_float(corner[0][at]), pvr_core_float(corner[1][at]), pvr_core_float(corner[2][at]));
	}
}

bool
pvr_core_triangle(struct pvr_core_triangle *t, const struct pvr_core_picture *picture, const uint32_t *corner[3])
{
	const struct pvr_core_state *s = &t->draw->state;
	double c[3][3], z[3], w[3], turn, deepest = 0;

	for (unsigned i = 0; i < 3; i++) {
		w[i] = pvr_core_float(corner[i][3]);
		c[i][0] = pvr_core_float(corner[i][0]) * (double)s->half[0] + w[i] * s->middle[0];
		c[i][1] = pvr_core_float(corner[i][1]) * (double)s->half[1] + w[i] * s->middle[1];
		c[i][2] = w[i];
		z[i] = pvr_core_float(corner[i][2]) * (double)s->depth + w[i] * s->near;
		if (!isfinite(c[i][0]) || !isfinite(c[i][1]) || !isfinite(z[i]) || !isfinite(w[i])) {
			return false;
		}
		for (unsigned k = 0; k < 2 && w[i] > 0; k++) {
			c[i][k] = floor(c[i][k] / w[i] * PVR_CORE_STEPS + 0.5) / PVR_CORE_STEPS * w[i];
		}
		deepest = w[i] > 0 ? fmax(deepest, z[i] / w[i]) : deepest;
	}
	turn = pvr_core_edges(t->edge, c);
	t->back = (turn > 0) == s->front_is_ccw;
	if (turn == 0 || (s->cull >> t->back & 1) != 0) {
		return false;
	}
	pvr_core_rectangles(t, picture);
	pvr_core_around(t, c);
	t->over_w = pvr_core_blend(t->edge, 1, 1, 1);
	t->depth = pvr_core_blend(t->edge, z[0], z[1], z[2]);
	if (s->bias) {
		pvr_core_bias(t, picture, deepest);
	}
	pvr_core_clips(t, corner);
	pvr_core_iterate(t, corner, w, NULL);
	return true;
}

bool
pvr_core_point(struct pvr_core_triangle *t, const struct pvr_core_picture *picture, const uint32_t *corner)
{
	const struct pvr_core_state *s = &t->draw->state;
	const double w = pvr_core_float(corner[3]);
	const double size = s->sized ? pvr_core_float(corner[4 + s->smooth + s->flat + s->linear]) : 1;
	double middle[2];
	struct pvr_core_plane place[2];

	if (!(w > 0) || !(size > 0)) {
		return false;
	}
	pvr_core_rectangles(t, picture);
	for (unsigned i = 0; i < 2; i++) {
		const uint32_t from = t->box[i], to = t->box[2 + i];

		middle[i] = pvr_core_float(corner[i]) / w * s->half[i] + s->middle[i];
		if (from < to) {
			t->box[i] = pvr_core_from(middle[i] - size / 2 - 1, from, to);
			t->box[2 + i] = pvr_core_from(middle[i] + size / 2 + 1, from, to);
		}
		t->side[i] = middle[i] - size / 2;
		t->side[2 + i] = middle[i] + size / 2;
	}
	t->square = true;
	t->over_w.at = 1 / w;
	t->depth.at = pvr_core_float(corner[2]) / w * s->depth + s->near;
	t->clips = (uint32_t)__builtin_popcount(s->clips);
	for (uint32_t i = 0; i < t->clips; i++) {
		t->clip[i] = (struct pvr_core_plane){ .at = pvr_core_float(corner[s->outputs - t->clips + i]) };
	}
	place[0] = (struct pvr_core_plane){ .x = 1 / size, .at = 0.5 - middle[0] / size };
	place[1] = (struct pvr_core_plane){ .y = 1 / size, .at = 0.5 - middle[1] / size };
	pvr_core_iterate(t, (const uint32_t *[3]){ corner, corner, corner }, (const double[3]){ w, w, w }, place);
	return true;
}

/* which side of an edge. A place on the edge itself is in the triangle that is to its right, or below it: so of two
 * triangles with one edge between them one has it, and the other has not */
static bool
pvr_core_side_of(const struct pvr_core_plane *e, const double place[2])
{
	const double at = pvr_core_at(e, place), slope = fabs(e->x) + fabs(e->y);

	if (fabs(at) > slope * PVR_CORE_NEAR_EDGE) {
		return at > 0;
	}
	return fabs(e->x) > slope * 1e-9 ? e->x > 0 : e->y > 0;
}

bool
pvr_core_inside(const struct pvr_core_triangle *t, const double place[2], float *depth)
{
	const double z = pvr_core_at(&t->depth, place);

	for (unsigned i = 0; i < 3 && !t->square && !t->line; i++) {
		if (!pvr_core_side_of(&t->edge[i], place)) {
			return false;
		}
	}
	for (unsigned i = 0; i < 2 && t->square; i++) {
		if (place[i] < t->side[i] || place[i] >= t->side[2 + i]) {
			return false;
		}
	}
	if (t->line && !pvr_core_leaves(t, place)) {
		return false;
	}
	for (unsigned i = 0; i < t->clips; i++) {
		if (pvr_core_at(&t->clip[i], place) < 0) {
			return false;
		}
	}
	*depth = (float)fmin(fmax(z, 0), 1);
	/* a hair over the end is rounding */
	return pvr_core_at(&t->over_w, place) > 0 && (!t->draw->state.clips_depth || (z > -1e-7 && z < 1 + 1e-7));
}

void
pvr_core_sample_place(uint32_t n, uint32_t sample, double place[2])
{
	const uint64_t all = pvr_pass_samples((uint32_t)__builtin_ctz(n));

	place[0] = (double)(all >> (8 * sample) & 0xf) / 16;
	place[1] = (double)(all >> (8 * sample + 4) & 0xf) / 16;
}
