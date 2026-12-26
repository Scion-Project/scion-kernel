/* SPDX-License-Identifier: MIT-0 */
/*
 * Which pixels a line has that is one pixel wide. Around the middle of a pixel lies a diamond that reaches to its sides; the
 * line has the pixels whose diamond it leaves (the rule of OpenGL and of Vulkan's Bresenham lines). So the pixel it ends in is
 * the next line's. A line that runs between two rows of pixels is a hair up and to the left, as OpenGL has it. Mesa's driver
 * offers this rule for this core, and the core has a bit, not set here, for the last pixel too:
 * https://gitlab.freedesktop.org/mesa/mesa/-/tree/main/src/imagination, csbgen/rogue/ppp.xml, linefilllastpixel.
 */
#include "pvr_core_parts.h"

#include <math.h>

#define PVR_CORE_HAIR   1e-5    /* pixels; along y the square of it */

bool
pvr_core_line(struct pvr_core_triangle *t, const struct pvr_core_picture *picture, const uint32_t *corner[2])
{
	const struct pvr_core_state *s = &t->draw->state;
	const double hair[2] = { PVR_CORE_HAIR, PVR_CORE_HAIR * PVR_CORE_HAIR };
	const uint32_t *ends[3] = { corner[0], corner[1], corner[1] };
	double w[3], z[2], along[2], length = 0;

	if (picture->samples != 1) {
		pvr_core_stop("not here: lines in a picture of several samples", picture->samples);
	}
	for (unsigned i = 0; i < 2; i++) {
		w[i] = pvr_core_float(corner[i][3]);
		z[i] = pvr_core_float(corner[i][2]) * (double)s->depth + w[i] * s->near;
		if (!(w[i] > 0)) {
			pvr_core_stop("not here: a line from behind the eye", corner[i][3]);
		}
		for (unsigned k = 0; k < 2; k++) {
			t->end[i][k] = pvr_core_float(corner[i][k]) / w[i] * s->half[k] + s->middle[k] - hair[k];
			if (!isfinite(t->end[i][k]) || !isfinite(z[i])) {
				return false;
			}
		}
	}
	w[2] = w[1];
	for (unsigned k = 0; k < 2; k++) {
		along[k] = t->end[1][k] - t->end[0][k];
		length += along[k] * along[k];
	}
	if (length == 0) {
		return false;
	}
	t->line = true;
	pvr_core_rectangles(t, picture);
	pvr_core_around(t, (const double[3][3]){ { t->end[0][0], t->end[0][1], 1 }, { t->end[1][0], t->end[1][1], 1 },
	    { t->end[1][0], t->end[1][1], 1 } });
	/* what an end counts goes from one to nothing along the line, and is the same across it; the third corner counts nothing */
	t->edge[1] = (struct pvr_core_plane){ along[0] / length / w[1], along[1] / length / w[1],
		-(t->end[0][0] * along[0] + t->end[0][1] * along[1]) / length / w[1] };
	t->edge[0] = (struct pvr_core_plane){ -t->edge[1].x * w[1] / w[0], -t->edge[1].y * w[1] / w[0], (1 - t->edge[1].at * w[1]) / w[0] };
	t->edge[2] = (struct pvr_core_plane){ 0 };
	t->over_w = pvr_core_blend(t->edge, 1, 1, 1);
	t->depth = pvr_core_blend(t->edge, z[0], z[1], z[1]);
	if (s->bias) {
		pvr_core_bias(t, picture, fmax(z[0] / w[0], z[1] / w[1]));
	}
	pvr_core_clips(t, ends);
	pvr_core_iterate(t, ends, w, NULL);
	return true;
}

/* the part of a line, from 0 to 1, that is in the diamond around `place` */
static bool
pvr_core_diamond(const double end[2][2], const double place[2], double part[2])
{
	part[0] = 0;
	part[1] = 1;
	for (unsigned side = 0; side < 4; side++) {
		const double x = (side & 1) != 0 ? 1 : -1, y = (side & 2) != 0 ? 1 : -1;
		const double from = x * (end[0][0] - place[0]) + y * (end[0][1] - place[1]) - 0.5;
		const double to = x * (end[1][0] - place[0]) + y * (end[1][1] - place[1]) - 0.5;

		if (from >= 0 && to >= 0) {
			return false;
		}
		if (from >= 0) {
			part[0] = fmax(part[0], from / (from - to));
		} else if (to >= 0) {
			part[1] = fmin(part[1], from / (from - to));
		}
	}
	return part[0] < part[1];
}

bool
pvr_core_leaves(const struct pvr_core_triangle *t, const double place[2])
{
	double part[2];

	return pvr_core_diamond(t->end, place, part) && part[1] < 1;
}
