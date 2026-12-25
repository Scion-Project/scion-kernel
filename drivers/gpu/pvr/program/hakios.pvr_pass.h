/* SPDX-License-Identifier: MIT-0 */
/*
 * What a PowerVR 71.x core is told of a picture as a whole. It is drawn in two jobs: the first runs the vertices and
 * sorts the triangles into tiles of 32 x 32 pixels, the second colours one tile after the other and stores it. Each has
 * one command with the values of the core's registers, and both are made here out of one description. Plain C with no
 * kernel headers and no floats, so that the kernel makes them itself (tools/pvr_graphics_test.c).
 *
 * The first four words of both commands are the kernel's and stay zero here: which picture it is and where its lists
 * grow from. So are two more of the first: the word and its value that say the second job has let go of the same lists.
 *
 * Sources: measured on the commands the stock driver sends for passes with one setting changed at a time; what most
 * values are for, from Mesa's src/imagination (Imagination Technologies, MIT; see NOTICE) for the older cores.
 */
#ifndef _HAKIOS_PVR_PASS_H_
#define _HAKIOS_PVR_PASS_H_

#include "hakios.pvr_scratch.h"
#include "hakios.pvr_target.h"

#include <stdbool.h>
#include <stdint.h>

#define PVR_GEOMETRY_WORDS      44u
#define PVR_FRAGMENT_WORDS      146u
#define PVR_PASS_SIDE_MOST      8192u
#define PVR_PASS_PIXEL_WORDS    8u              /* the core has no more for a pixel */

enum pvr_depth_kind {
	PVR_DEPTH_32F = 0,
	PVR_DEPTH_24_STENCIL_8 = 1,
	PVR_DEPTH_16 = 2,
	PVR_DEPTH_32F_STENCIL_8 = 3,            /* 8 bytes a pixel */
};

/* what a pixel is before anything is drawn, and after: a depth or a stencil */
struct pvr_plane {
	bool here;
	bool loads;                     /* what is in memory; else the value of the pass */
	bool stores;
};

struct pvr_pass_depth {
	enum pvr_depth_kind kind;
	struct pvr_plane depth, stencil;
	uint64_t va, stencil_va;        /* the same when both are in one image */
	uint32_t width, height;         /* of the image's level; 0: the picture's */
	uint32_t bytes;                 /* of the image, or of both */
	uint32_t clear;                 /* as the image has it: a float's bits, or 16 or 24 bits */
	uint8_t clear_stencil;
};

/* the shader that gives a tile its colours before anything is drawn (hakios.pvr_launch.h): places in the PDS heap */
struct pvr_background {
	uint32_t launch;                /* pvr_fragment_piece()'s; 0: there is none */
	uint32_t shared_code, shared_data;
	uint32_t shared_data_words, shared_registers;
};

/* what a finished tile stores */
struct pvr_stores {
	uint32_t program;               /* the place in the PDS heap of what starts pvr_tile_end()'s shader */
	uint32_t images;
	uint32_t image[PVR_STORES_MOST][PVR_IMAGE_JOB_WORDS];   /* pvr_target_image() */
};

struct pvr_pass {
	uint32_t width, height;         /* pixels, 1 to PVR_PASS_SIDE_MOST */
	uint8_t samples_log2;           /* 0 to 3 */
	uint8_t pixel_words;            /* of all its targets, up to PVR_PASS_PIXEL_WORDS */

	/* the first job */
	uint64_t root;                  /* of its list (pvr_vdm_root()) */
	uint64_t regions;               /* 8 bytes and more for each tile, the core's own; both jobs */
	uint64_t borders;               /* a table of colours for samplers; both */
	uint64_t zeros;                 /* 64 bytes: how to make colours out of YUV images, which nobody has; both */
	uint32_t vertex_shared;         /* registers: the most any vertex shader of the picture shares */
	uint32_t vertex_scratch;        /* pvr_scratch() of the one that needs most, or 0 */

	/* the second */
	struct pvr_stores end;
	bool everywhere;                /* also tiles where nothing is drawn: their colours were given, and are stored */
	bool atomics;                   /* a fragment shader changes memory with atomics */
	struct pvr_background background;
	struct pvr_pass_depth depth;
	uint32_t fragment_scratch;

	/* When a picture is too large for the core's lists, what there is of it is drawn and stored, and then the rest is
	 * drawn over it. That wants every target in memory, also one the pass does not store in the end */
	struct pvr_stores spill;
	struct pvr_background again;    /* ->background's part from then on: the targets as they are in memory */
};

static inline void
pvr_pass_pair(uint32_t *w, uint64_t v)
{
	w[0] = (uint32_t)v;
	w[1] = (uint32_t)(v >> 32);
}

/* where the samples of a pixel are, in sixteenths: four bits a coordinate */
static inline uint64_t
pvr_pass_samples(uint32_t log2)
{
	static const uint64_t place[4] = { 0x88, 0x44cc, 0xeaa26e26, 0x1ffb71d3359db759ull };

	return place[log2 & 3];
}

/* the bits of the float nearest to n / d / 2^shift. n below 2^48, n and d not 0 */
static inline uint32_t
pvr_pass_float(uint64_t n, uint32_t d, uint32_t shift)
{
	const uint32_t up = (uint32_t)__builtin_clzll(n);
	const uint64_t q = (n << up) / d;
	const uint32_t top = 63u - (uint32_t)__builtin_clzll(q);        /* 23 bits and more are below it */
	const uint32_t cut = top - 23;
	const uint64_t rest = (q & ((1ull << cut) - 1)) << 1 | ((n << up) % d != 0);
	uint32_t m = (uint32_t)(q >> cut);
	uint32_t e = 127u + top - up - shift;

	m += rest > 1ull << cut || (rest == 1ull << cut && (m & 1) != 0);
	if (m == 1u << 24) {
		m >>= 1;
		e++;
	}
	return e << 23 | (m & 0x7fffffu);
}

/* 0 to 2 for up to 2, 4 and 8 words a pixel */
static inline uint32_t
pvr_pass_pixel_size(uint32_t words)
{
	return words <= 2 ? 0 : words <= 4 ? 1 : 2;
}

static inline bool
pvr_pass_valid(const struct pvr_pass *p)
{
	return p->width >= 1 && p->width <= PVR_PASS_SIDE_MOST && p->height >= 1 && p->height <= PVR_PASS_SIDE_MOST &&
	    p->samples_log2 <= 3 && p->pixel_words <= PVR_PASS_PIXEL_WORDS && p->end.images <= PVR_STORES_MOST &&
	    p->spill.images <= PVR_STORES_MOST && pvr_scratch_valid(p->vertex_scratch) && pvr_scratch_valid(p->fragment_scratch);
}

static inline void
pvr_pass_geometry(uint32_t w[PVR_GEOMETRY_WORDS], const struct pvr_pass *p)
{
	for (uint32_t i = 0; i < PVR_GEOMETRY_WORDS; i++) {
		w[i] = 0;
	}
	pvr_pass_pair(&w[0x04], p->regions);
	pvr_pass_pair(&w[0x06], p->root | 0x2000000000000ull);
	w[0x08] = 0x3b9ed528u;          /* these five are the same for every picture; what they do is not known */
	w[0x0e] = 0x000d8c00u;
	w[0x0f] = w[0x10] = w[0x11] = 0x20u;
	pvr_pass_pair(&w[0x12], p->borders);
	pvr_pass_pair(&w[0x14], p->zeros);
	w[0x17] = (p->vertex_shared + 63) / 64 << 16;
	pvr_pass_pair(&w[0x1a], pvr_pass_samples(p->samples_log2));
	w[0x1c] = 1;
	w[0x1d] = 0x202;
	w[0x1e] = 1;
	w[0x21] = (p->height - 1) << 16 | (p->width - 1);
	w[0x23] = p->samples_log2 == 2 ? 5 : (1u << p->samples_log2) - 1;
	w[0x24] = 3;
	pvr_scratch_words(&w[0x26], p->vertex_scratch);
}

static inline void
pvr_pass_depth_words(uint32_t w[PVR_FRAGMENT_WORDS], const struct pvr_pass *p)
{
	const struct pvr_pass_depth *d = &p->depth;
	const struct pvr_plane *z = &d->depth, *s = &d->stencil;
	const uint32_t log2 = pvr_target_log2(d->width != 0 ? d->width : p->width) << 24;
	const uint32_t log2_y = pvr_target_log2(d->height != 0 ? d->height : p->height);
	const bool plain = (!z->here || (!z->loads && z->stores)) && (!s->here || (!s->loads && s->stores));

	if (!z->here && !s->here) {
		return;
	}
	w[0x0d] = z->here && !z->loads ? d->clear : 0;
	w[0x0e] |= s->here ? d->clear_stencil : 0;
	if (z->here && (d->kind == PVR_DEPTH_16 || d->kind == PVR_DEPTH_24_STENCIL_8)) {
		w[0x11] |= 0x800u;
		w[0x12] |= 0x800u;
	}
	w[0x18] |= (uint32_t)d->kind << 17 | (z->here && z->loads ? 0x200u : 0) | (s->here && s->loads ? 0x100u : 0) |
	    (z->here && z->stores ? 0x2000u : 0) | (s->here && s->stores ? 0x1000u : 0) | (plain ? 0 : 0x400000u);
	if (z->here) {
		pvr_pass_pair(&w[0x2e], d->va);
		pvr_pass_pair(&w[0x30], d->va);
	}
	if (s->here) {
		pvr_pass_pair(&w[0x32], d->stencil_va);
		pvr_pass_pair(&w[0x34], d->stencil_va);
	}
	w[0x38] = 0x400000u | log2 | log2_y << 29;
	w[0x39] = log2_y >> 3;
	w[0x3a] = p->height - 1;
	w[0x3b] = p->width - 1;
	w[0x88] |= (z->here ? 0x80u : 0) | (s->here ? 0x100u : 0);
	w[0x89] = w[0x8a] = d->bytes;
}

static inline void
pvr_pass_background(uint32_t w[5], const struct pvr_background *b)
{
	w[0] = b->launch;
	w[1] = b->shared_code;
	w[2] = b->shared_data;
	w[3] = 0;
	w[4] = (b->shared_registers + 63) / 64 << 27 | (b->shared_data_words + 3) / 4;
}

/* how many tiles the core colours at once: fewer when a pixel, or its samples, take much of its storage. More than the
 * stock driver allows is said to lock the core up */
static inline uint32_t
pvr_pass_at_once(const struct pvr_pass *p)
{
	static const uint8_t tiles[2][3] = { { 4, 4, 3 }, { 4, 3, 1 } };

	return tiles[p->samples_log2 != 0][pvr_pass_pixel_size(p->pixel_words)];
}

static inline void
pvr_pass_fragment_for(uint32_t w[PVR_FRAGMENT_WORDS], const struct pvr_pass *p, const struct pvr_stores *end)
{
	/* 2 - sqrt(3), sqrt(3), and 16 over their difference: a triangle's edges flatter or steeper than these angles are
	 * looked at in another way */
	const uint64_t low = 0x89309cull, high = 0xddb3d9ull, scale = 0xaed9e85dull;

	for (uint32_t i = 0; i < PVR_FRAGMENT_WORDS; i++) {
		w[i] = 0;
	}
	w[0x04] = pvr_pass_pixel_size(p->pixel_words);
	w[0x0e] = p->background.launch != 0 ? 0x200u : 0;
	w[0x0f] = w[0x10] = p->samples_log2;
	w[0x11] = w[0x12] = 0x787000u;
	w[0x13] = w[0x14] = pvr_pass_at_once(p) << 16 | 0x7500u | (p->everywhere ? 0x40u : 0);
	w[0x15] = end->program;
	w[0x18] = p->end.images == 0 ? 1 : 0;
	w[0x1a] = w[0x1b] = (p->height - 1) << 16 | (p->width - 1);
	w[0x1d] = pvr_pass_float(low, p->width, 25);
	w[0x1e] = pvr_pass_float(low, p->height, 25);
	w[0x1f] = pvr_pass_float(high, p->width, 23);
	w[0x20] = pvr_pass_float(high, p->height, 23);
	w[0x21] = pvr_pass_float(scale * p->width, 1, 28);
	w[0x22] = pvr_pass_float(scale * p->height, 1, 28);
	pvr_pass_pair(&w[0x24], p->regions);
	pvr_pass_pair(&w[0x26], p->borders);
	pvr_pass_pair(&w[0x28], p->zeros);
	pvr_pass_pair(&w[0x2a], p->zeros);
	for (uint32_t i = 0; i < end->images * PVR_IMAGE_JOB_WORDS; i++) {
		w[0x3e + i] = end->image[i / PVR_IMAGE_JOB_WORDS][i % PVR_IMAGE_JOB_WORDS];
	}
	w[0x6e] = 0x000d8c00u;
	w[0x6f] = w[0x70] = w[0x71] = 0x20u;
	pvr_pass_background(&w[0x72], &p->background);
	pvr_pass_background(&w[0x78], &p->again);
	pvr_pass_pair(&w[0x84], pvr_pass_samples(p->samples_log2));
	w[0x88] = (p->spill.images > p->end.images ? 0x80000u : 0) | (p->atomics ? 8u : 0);
	pvr_scratch_words(&w[0x8c], p->fragment_scratch);
	w[0x8e] = 0x10;
	pvr_pass_depth_words(w, p);
}

static inline void
pvr_pass_fragment(uint32_t w[PVR_FRAGMENT_WORDS], const struct pvr_pass *p)
{
	pvr_pass_fragment_for(w, p, &p->end);
}

/* The command that draws and stores what there is when the core's lists are full. The firmware runs it as often as that
 * happens, and the one above at the end.
 * It goes to all tiles, also when the picture needs only those that something is drawn in: what comes behind it takes every
 * target from memory, in tiles that nothing was drawn in so far too, and there nobody would have put what the picture
 * begins with. The stock driver's command was measured for a picture that clears nothing, and does not say so */
static inline void
pvr_pass_fragment_spill(uint32_t w[PVR_FRAGMENT_WORDS], const struct pvr_pass *p)
{
	struct pvr_pass spill = *p;

	spill.depth.depth.stores = p->depth.depth.here;
	spill.depth.stencil.stores = p->depth.stencil.here;
	spill.everywhere = true;
	pvr_pass_fragment_for(w, &spill, &p->spill);
}

#endif /* _HAKIOS_PVR_PASS_H_ */
