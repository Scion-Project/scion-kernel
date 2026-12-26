/* SPDX-License-Identifier: MIT-0 */
/* The program that makes a triangle's coefficients, as hakios.pvr_launch.h describes it: for each of its steps two words, where
 * they come from and where they go. */
#include "pvr_core_parts.h"

#include "pvr_isa.h"

#include <math.h>
#include <stddef.h>

#define PVR_CORE_LAST           (1u << 31)      /* second word: no step behind this one */
#define PVR_CORE_KIND(source)   ((source) & 0xff800000u)
#define PVR_CORE_FLAT           0u
#define PVR_CORE_PLANE          0x03000000u
#define PVR_CORE_IN_POINT       0x03800000u
#define PVR_CORE_NUMBER         0x04000000u
#define PVR_CORE_BY_W           0x10000u        /* first word: over w */

static void
pvr_core_give(struct pvr_core_triangle *t, uint32_t to, struct pvr_core_plane p)
{
	if (to >= t->draw->coefficients) {
		pvr_core_stop("a coefficient the record has no room for", to);
	}
	t->coefficient[to][PVR_PLANE_X] = pvr_core_bits((float)p.x);
	t->coefficient[to][PVR_PLANE_Y] = pvr_core_bits((float)p.y);
	t->coefficient[to][PVR_PLANE_AT] = pvr_core_bits((float)p.at);
}

/* a word of the vertices as a plane. Over w it needs the edges as they are, else each corner's w with it */
static struct pvr_core_plane
pvr_core_word(const struct pvr_core_triangle *t, const uint32_t *corner[3], const double w[3], uint32_t word, bool by_w)
{
	struct pvr_core_plane p = { 0 };

	if (t->square) {
		p.at = pvr_core_float(corner[0][word]) / (by_w ? w[0] : 1);
		return p;
	}
	for (unsigned i = 0; i < 3; i++) {
		const double a = pvr_core_float(corner[i][word]) * (by_w ? 1 : w[i]);

		p.x += a * t->edge[i].x;
		p.y += a * t->edge[i].y;
		p.at += a * t->edge[i].at;
	}
	return p;
}

static void
pvr_core_step(struct pvr_core_triangle *t, const uint32_t *corner[3], const double w[3], const struct pvr_core_plane *place,
    uint32_t source, uint32_t to)
{
	const struct pvr_core_state *s = &t->draw->state;
	const uint32_t parts = (source >> 18 & 3) + 1, slot = (source & 0xff) / 2, before = 1u + s->reads_depth;
	const uint32_t kind = PVR_CORE_KIND(source);

	if ((source & 1) != 0 || (source >> 8 & 0xff) != (source & 0xff) || to + parts > t->draw->coefficients) {
		pvr_core_stop("a step of coefficients that is not known", source);
	}
	if (kind == PVR_CORE_NUMBER) {
		t->coefficient[to][PVR_PLANE_X] = t->number;
		t->coefficient[to][PVR_PLANE_Y] = t->coefficient[to][PVR_PLANE_AT] = 0;
		return;
	}
	for (uint32_t i = 0; i < parts; i++) {
		const uint32_t word = 4 + slot + i - before;

		if (kind == PVR_CORE_IN_POINT && slot == 0 && i < 2) {
			/* a shader for points and for others looks at it for points only: nobody may take this for a place */
			pvr_core_give(t, to + i, place != NULL ? place[i] : (struct pvr_core_plane){ .at = NAN });
		} else if (kind == PVR_CORE_PLANE && slot + i < before) {
			pvr_core_give(t, to + i, slot + i == 0 ? t->over_w : t->depth);
		} else if (slot < before || word >= 4 + s->smooth + s->flat + s->linear) {
			pvr_core_stop("a coefficient from a word a vertex does not have for fragments", source);
		} else if (kind == PVR_CORE_PLANE) {
			pvr_core_give(t, to + i, pvr_core_word(t, corner, w, word, (source & PVR_CORE_BY_W) != 0));
		} else if (kind == PVR_CORE_FLAT) {
			t->coefficient[to + i][PVR_PLANE_X] = t->coefficient[to + i][PVR_PLANE_Y] = 0;
			t->coefficient[to + i][PVR_PLANE_AT] = corner[0][word];
		} else {
			pvr_core_stop("a step of coefficients that is not known", source);
		}
	}
}

void
pvr_core_iterate(struct pvr_core_triangle *t, const uint32_t *corner[3], const double w[3], const struct pvr_core_plane *place)
{
	const struct pvr_core_draw *d = t->draw;

	/* what no step gives is what the triangle before it left there: nobody may read it */
	for (uint32_t i = 0; i < d->coefficients; i++) {
		for (unsigned k = 0; k < 3; k++) {
			t->coefficient[i][k] = PVR_CORE_UNWRITTEN;
		}
	}
	for (uint32_t i = 0; i < d->iterate_words; i += 2) {
		pvr_core_step(t, corner, w, place, d->iterate[i], d->iterate[i + 1] >> 22 & 0x1ff);
		if ((d->iterate[i + 1] & PVR_CORE_LAST) != 0) {
			return;
		}
	}
	if (d->iterate_words != 0) {
		pvr_core_stop("coefficients without a last step", d->iterate_words);
	}
}
