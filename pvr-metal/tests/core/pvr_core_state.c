/* SPDX-License-Identifier: MIT-0 */
/* The words that say what becomes of a draw's triangles, read as hakios.pvr_ppp.h describes them, without its makers. */
#include "pvr_core_parts.h"

#include <string.h>

#define PVR_CORE_HEAD           0x00ff0d87u     /* the first word: which words there are. Always these here, */
#define PVR_CORE_HAS_BACK       0x08u           /* ... and these where they are needed */
#define PVR_CORE_HAS_STENCIL    0x10u

float
pvr_core_float(uint32_t bits)
{
	float f;

	memcpy(&f, &bits, sizeof(f));
	return f;
}

uint32_t
pvr_core_bits(float f)
{
	uint32_t bits;

	memcpy(&bits, &f, sizeof(bits));
	return bits;
}

static void
pvr_core_side(struct pvr_core_side *side, uint32_t w, uint32_t stencil)
{
	side->shape = w >> 28;
	side->seen = w >> 25 & 7;
	side->keeps_depth = (w >> 21 & 1) == 0;
	side->depth = w >> 17 & 7;
	side->stencil = (struct pvr_core_stencil){ .compare = stencil >> 25 & 7, .fail = stencil >> 22 & 7, .depth_fail = stencil >> 19 & 7,
		.pass = stencil >> 16 & 7, .read = stencil >> 8 & 0xff, .write = stencil & 0xff, .reference = w & 0xff };
}

/* where a triangle is on the picture; behind it how small w may be, which nothing here comes near to */
static void
pvr_core_state_place(struct pvr_core_state *s, const uint32_t *w)
{
	s->middle[0] = pvr_core_float(w[0]);
	s->half[0] = pvr_core_float(w[1]);
	s->middle[1] = pvr_core_float(w[2]);
	s->half[1] = pvr_core_float(w[3]);
	s->near = pvr_core_float(w[4]);
	s->depth = pvr_core_float(w[5]);
	if (!(pvr_core_float(w[6]) > 0)) {
		pvr_core_stop("a state without a least w", w[6]);
	}
}

static void
pvr_core_state_outputs(struct pvr_core_state *s, const uint32_t *w)
{
	const uint32_t cull = w[4];

	s->outputs = w[0] >> 24;
	s->reads_depth = (w[0] >> 21 & 1) != 0;
	s->sized = (w[0] >> 18 & 1) != 0;
	s->clips = w[0] & 0xff;
	s->linear = w[1] >> 16 & 0xff;
	s->flat = w[1] >> 8 & 0xff;
	s->smooth = w[1] & 0xff;
	s->front_is_ccw = (cull >> 16 & 1) != 0;
	s->numbered = (cull >> 12 & 1) != 0;
	s->clips_depth = (cull >> 10 & 1) != 0;
	s->cull = cull & 3;
	if (4 + s->smooth + s->flat + s->linear + s->sized + (uint32_t)__builtin_popcount(s->clips) != s->outputs) {
		pvr_core_stop("a vertex of another size than its parts together", s->outputs);
	}
	if ((cull & ~0x11403u) != 0x2a0u || (w[0] & 0xffff00u & ~0x240000u) != 0x10000u || w[2] != 0 || w[3] != 0) {
		pvr_core_stop("a state with bits nobody knows", cull);
	}
}

bool
pvr_core_state(struct pvr_core_state *s, const uint32_t *w, uint32_t n)
{
	const bool back = (w[0] & PVR_CORE_HAS_BACK) != 0, stencil = (w[0] & PVR_CORE_HAS_STENCIL) != 0;
	const uint32_t front = w[2], front_stencil = w[3];
	uint32_t at = 4;

	if ((w[0] & ~(PVR_CORE_HAS_BACK | PVR_CORE_HAS_STENCIL)) != PVR_CORE_HEAD || n != 23u + back + stencil) {
		return false;
	}
	memset(s, 0, sizeof(*s));
	s->bias = (w[1] >> 17 & 1) != 0;
	s->stencil = (w[1] >> 18 & 1) != 0;
	if (s->stencil != stencil || (w[1] >> 19 & 1) != back) {
		return false;
	}
	pvr_core_side(&s->side[0], front, front_stencil);
	s->side[1] = s->side[0];
	if (back || stencil) {
		const uint32_t other = back ? w[at] : front;

		at += back;
		pvr_core_side(&s->side[1], other, stencil ? w[at] : front_stencil);
		at += stencil;
	}
	at += 2;                        /* the fragment shader's data and its record: pvr_core_list.c */
	if ((w[at] >> 31) != 1) {
		return false;
	}
	s->tile[0] = w[at] >> 16 & 0x3ff;
	s->tile[2] = w[at] & 0x3ff;
	s->tile[1] = w[at + 1] >> 16 & 0x3ff;
	s->tile[3] = w[at + 1] & 0x3ff;
	pvr_core_state_place(s, &w[at + 2]);
	pvr_core_state_outputs(s, &w[at + 9]);
	return w[at + 14] == 0 && w[at + 15] == 0 && w[at + 16] == 0 && at + 17 == n;
}
