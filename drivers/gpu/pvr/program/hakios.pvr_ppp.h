/* SPDX-License-Identifier: MIT-0 */
/*
 * What a PowerVR 71.x core does with a vertex's triangle: a block of words in memory, named by the command list
 * (hakios.pvr_vdm.h). It says where the triangle goes on the picture, which side of it is seen, how its depth and its
 * stencil are looked at, and which record of small programs colours it (hakios.pvr_launch.h). Plain C with no kernel
 * headers (tools/pvr_graphics_test.c).
 *
 * A block here always says everything, 23 to 25 words. The core would take less (the first word tells which are there,
 * and what is left out stays as it was), but one that says everything can be made once for a pipeline and named again.
 *
 * Sources: what each word is, from the older cores in Mesa's src/imagination/csbgen/rogue/ppp.xml (Imagination
 * Technologies, MIT; see NOTICE); that they are the same here, and every value, measured on the stock driver's blocks.
 */
#ifndef _HAKIOS_PVR_PPP_H_
#define _HAKIOS_PVR_PPP_H_

#include <stdbool.h>
#include <stdint.h>

#define PVR_PPP_WORDS_MOST      25u
#define PVR_PPP_END_WORDS       3u

/* in the order of Metal's MTLCompareFunction */
enum pvr_compare {
	PVR_NEVER, PVR_LESS, PVR_EQUAL, PVR_LESS_EQUAL, PVR_GREATER, PVR_NOT_EQUAL, PVR_GREATER_EQUAL, PVR_ALWAYS
};

/* in the order of Metal's MTLStencilOperation */
enum pvr_stencil_op {
	PVR_KEEP, PVR_ZERO, PVR_REPLACE, PVR_INCREMENT_CLAMP, PVR_DECREMENT_CLAMP, PVR_INVERT, PVR_INCREMENT_WRAP,
	PVR_DECREMENT_WRAP
};

struct pvr_stencil {
	enum pvr_compare compare;
	enum pvr_stencil_op fail, depth_fail, pass;
	uint8_t read, write, reference;
};

/* PVR_SHAPE_: what is drawn, as the unit that decides what is seen wants to know it */
enum pvr_shape { PVR_SHAPE_TRIANGLE = 0, PVR_SHAPE_LINE = 1, PVR_SHAPE_POINT = 4 };

/* how much is known of a fragment before its shader ran */
enum pvr_seen {
	PVR_SEEN_OPAQUE = 0,            /* what is behind it need not be coloured */
	PVR_SEEN_THROUGH = 1,           /* what is behind it matters: blended, some colours kept, may be given up, or it stores to memory */
	PVR_SEEN_HOLES = 2,             /* the shader says whether it is there, and only then its depth is kept */
	PVR_SEEN_LATE = 5,              /* the shader gives the depth, or stores to memory if it is seen */
};

/* which way round a triangle's corners go on the picture, y down, and which side is not drawn */
enum pvr_cull { PVR_CULL_NONE = 0, PVR_CULL_FRONT = 1, PVR_CULL_BACK = 2 };

struct pvr_viewport {
	float x, y, width, height;      /* pixels; from the top left */
	float near, far;
};

struct pvr_ppp {
	enum pvr_shape shape;
	enum pvr_seen seen;
	enum pvr_compare depth;
	bool keeps_depth;               /* what is seen becomes the depth to compare with */
	bool bias;                      /* pvr_vdm_bias() counts */
	bool stencil;
	struct pvr_stencil front, back;
	uint8_t width;                  /* a line's, in sixteenths of a pixel, 16 and up */
	enum pvr_cull cull;
	bool front_is_ccw;
	bool clamps_depth;              /* not cut off at near and far; the shader has to give the depth between them */
	bool numbered;                  /* fragments ask for the primitive's number */
	bool reads_depth;               /* ... for their own depth */
	bool stores_early;              /* they store to memory, and only those that are seen run at all */

	struct pvr_viewport viewport;
	uint16_t tile_x0, tile_y0, tile_x1, tile_y1;    /* nothing is drawn in other tiles; x1 < x0: nothing at all */

	uint32_t record;                /* number of the record that starts the fragment shader */
	uint32_t shared_data;           /* data of the program that fills its shared registers; 0: it has none */
	/* a vertex gives: its place, then what fragments get over w, not over w, the first corner's, then what follows */
	uint8_t smooth, linear, flat;
	bool sized;                     /* a point's size */
	uint8_t clips;                  /* a bit for each clip distance */
};

/* the words of one vertex: what pvr_vdm_vertices() is told as well */
static inline uint32_t
pvr_ppp_outputs(const struct pvr_ppp *s)
{
	return 4u + s->smooth + s->flat + s->linear + s->sized + (uint32_t)__builtin_popcount(s->clips);
}

static inline uint32_t
pvr_ppp_bits(float f)
{
	union { float f; uint32_t u; } both = { .f = f };

	return both.u;
}

static inline uint32_t
pvr_ppp_side(const struct pvr_ppp *s, const struct pvr_stencil *side)
{
	return (uint32_t)s->shape << 28 | (uint32_t)s->seen << 25 | (s->keeps_depth ? 0 : 1u << 21) |
	    (uint32_t)s->depth << 17 | (uint32_t)(s->width - 1u) << 8 | (s->stencil ? side->reference : 0u);
}

static inline uint32_t
pvr_ppp_stencil(const struct pvr_ppp *s, const struct pvr_stencil *side)
{
	if (!s->stencil) {
		return (uint32_t)PVR_ALWAYS << 25;
	}
	return (uint32_t)side->compare << 25 | (uint32_t)side->fail << 22 | (uint32_t)side->depth_fail << 19 |
	    (uint32_t)side->pass << 16 | (uint32_t)side->read << 8 | side->write;
}

/* the viewport as the core has it, from -1..1, y up, to pixels, y down: six floats' bits */
#define PVR_PPP_PLACE_WORDS     6u

/* how many words were written, PVR_PPP_WORDS_MOST and fewer. s->viewport is not looked at: a kernel has no floats */
static inline uint32_t
pvr_ppp_block_at(uint32_t w[PVR_PPP_WORDS_MOST], const struct pvr_ppp *s, const uint32_t place[PVR_PPP_PLACE_WORDS])
{
	const uint32_t front = pvr_ppp_side(s, &s->front), back = pvr_ppp_side(s, &s->back);
	const uint32_t front_stencil = pvr_ppp_stencil(s, &s->front), back_stencil = pvr_ppp_stencil(s, &s->back);
	const bool sides = front != back || front_stencil != back_stencil;
	const uint32_t varyings = (uint32_t)s->smooth + s->flat + s->linear;
	uint32_t n = 0;

	w[n++] = 0x00ff0d87u | (s->stencil ? 0x10u : 0) | (sides ? 0x08u : 0);
	w[n++] = (s->stores_early ? 0x2ff10000u : 0x20110000u) | (s->bias ? 0x20000u : 0) | (s->stencil ? 0x40000u : 0) | (sides ? 0x80000u : 0);
	w[n++] = front;
	w[n++] = front_stencil;
	if (sides) {
		w[n++] = back;
	}
	if (s->stencil) {
		w[n++] = back_stencil;
	}
	w[n++] = s->shared_data;
	w[n++] = (varyings != 0 ? 0x80000000u : 0) | s->record;
	if (s->tile_x1 < s->tile_x0 || s->tile_y1 < s->tile_y0) {
		w[n++] = 0x83ff0000u;
		w[n++] = 0x03ff0000u;
	} else {
		w[n++] = 0x80000000u | (uint32_t)s->tile_x0 << 16 | s->tile_x1;
		w[n++] = (uint32_t)s->tile_y0 << 16 | s->tile_y1;
	}
	for (uint32_t i = 0; i < PVR_PPP_PLACE_WORDS; i++) {
		w[n++] = place[i];
	}
	w[n++] = 0x29e12e13u;           /* w is at least this, 1e-13 */
	w[n++] = pvr_ppp_outputs(s) << 24 | (s->reads_depth ? 0x200000u : 0) | 0x10000u | (s->sized ? 0x40000u : 0) | s->clips;
	w[n++] = (uint32_t)s->linear << 16 | (uint32_t)s->flat << 8 | s->smooth;
	w[n++] = 0;
	w[n++] = 0;
	w[n++] = (s->front_is_ccw ? 0x10000u : 0) | (s->numbered ? 0x1000u : 0) | 0x2a0u | (s->clamps_depth ? 0 : 0x400u) |
	    (uint32_t)s->cull;
	w[n++] = 0;
	w[n++] = 0;
	w[n++] = 0;
	return n;
}

static inline uint32_t
pvr_ppp_block(uint32_t w[PVR_PPP_WORDS_MOST], const struct pvr_ppp *s)
{
	const struct pvr_viewport *v = &s->viewport;
	const uint32_t place[PVR_PPP_PLACE_WORDS] = {
		pvr_ppp_bits(v->x + v->width / 2), pvr_ppp_bits(v->width / 2),
		pvr_ppp_bits(v->y + v->height / 2), pvr_ppp_bits(-v->height / 2),
		pvr_ppp_bits(v->near), pvr_ppp_bits(v->far - v->near),
	};

	return pvr_ppp_block_at(w, s, place);
}

/* what a list ends with (pvr_vdm_end()): the picture is this many tiles wide and high */
static inline void
pvr_ppp_end(uint32_t w[PVR_PPP_END_WORDS], uint32_t tiles_x, uint32_t tiles_y)
{
	w[0] = 0x02000000u;
	w[1] = (tiles_x - 1) << 18 | (tiles_y - 1);
	w[2] = 0;
}

#endif /* _HAKIOS_PVR_PPP_H_ */
