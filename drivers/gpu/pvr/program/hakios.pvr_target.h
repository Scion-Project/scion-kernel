/* SPDX-License-Identifier: MIT-0 */
/*
 * How a finished tile of a PowerVR 71.x core gets into memory. While a picture is drawn its pixels are in the core;
 * when a tile is through, a small shader runs that says once for each image where it is, how a pixel is packed and
 * which of the pixel's words to take. The rest about the image is in the fragment job (hakios.pvr_pass.h). Plain C
 * with no kernel headers (tools/pvr_graphics_test.c).
 *
 * The address is in the shader's own instructions, so there is one shader for every set of images.
 *
 * Source: measured on the shaders the stock driver makes for this, one setting of a pass changed at a time. The names of
 * the packing's fields are those of Mesa's src/imagination/csbgen/volcanic/pbestate.xml (Imagination Technologies, MIT;
 * see NOTICE).
 */
#ifndef _HAKIOS_PVR_TARGET_H_
#define _HAKIOS_PVR_TARGET_H_

#include <stdbool.h>
#include <stdint.h>

#define PVR_STORES_MOST         8u              /* images one pass can store to */
#define PVR_IMAGE_JOB_WORDS     6u              /* what the fragment job says of each */

/* how the core packs a pixel: the bits of each part, from the lowest on */
enum pvr_pack {
	PVR_PACK_8_8_8_8 = 0x00,
	PVR_PACK_5_5_5_1 = 0x02,                /* this one and the next two were not seen in the stock driver's shaders */
	PVR_PACK_1_5_5_5 = 0x03,
	PVR_PACK_4_4_4_4 = 0x04,
	PVR_PACK_16_16_16_16 = 0x06,            /* whole numbers */
	PVR_PACK_F16_F16_F16_F16 = 0x08,
	PVR_PACK_32_32_32_32 = 0x09,
	PVR_PACK_10_10_10_2 = 0x0c,
	PVR_PACK_5_6_5 = 0x12,
	PVR_PACK_F11_F11_F10 = 0x1b,
	PVR_PACK_8_8 = 0x1e,
	PVR_PACK_16_16 = 0x20,
	PVR_PACK_F16_F16 = 0x22,
	PVR_PACK_32_32 = 0x23,
	PVR_PACK_8 = 0x28,
	PVR_PACK_16 = 0x2a,
	PVR_PACK_F16 = 0x2c,
	PVR_PACK_32 = 0x2d,
};

/* bytes: how iOS lays out what others see, and the least that is asked of here. The core's own words for it count bytes, and
 * nothing is known that asks for more: https://gitlab.freedesktop.org/mesa/mesa/-/tree/main/src/imagination, csbgen/rogue/pbestate.xml */
#define PVR_ROWS_ALIGN          64u

struct pvr_store {
	uint64_t va;                    /* a multiple of PVR_ROWS_ALIGN for an image in rows, of 4 for one in the core's order: its small levels are packed */
	enum pvr_pack pack;
	bool normalised;                /* 0 to 1 becomes 0 to the most there is */
	bool halves;                    /* the pixel is kept as half floats; bytes and words as they are, else */
	bool averages;                  /* one pixel out of its samples */
	uint8_t word;                   /* the first of the pixel's words */
	uint8_t srgb;                   /* 0; 1: the curve for all but alpha; 3: for an image of two components */
	uint8_t swizzle[4];             /* which component goes first, second... 0 to 3, or 5: there is none */
	uint32_t stride;                /* pixels from one row to the next, even; 0: not in rows, but in the core's order */
	uint32_t width, height;         /* of the image's level, which says what that order is; 0: the picture's */
};

/* log2, rounded up */
static inline uint32_t
pvr_target_log2(uint32_t side)
{
	return side <= 1 ? 0 : 32u - (uint32_t)__builtin_clz(side - 1);
}

/* the job's words for an image; width, height: the picture's, which can be smaller than what it is drawn to */
static inline void
pvr_target_image(uint32_t w[PVR_IMAGE_JOB_WORDS], const struct pvr_store *s, uint32_t width, uint32_t height)
{
	const uint32_t x = pvr_target_log2(s->width != 0 ? s->width : width), y = pvr_target_log2(s->height != 0 ? s->height : height);
	uint64_t state = 1u << 8 | (uint32_t)s->srgb << 5;

	for (uint32_t i = 0; i < 4; i++) {
		state |= (uint32_t)s->swizzle[i] << (10 + 3 * i);
	}
	if (s->stride == 0) {
		state |= 1u << 22 | (uint64_t)x << 24 | (uint64_t)y << 29;
	}
	w[0] = (uint32_t)state;
	w[1] = (uint32_t)(state >> 32);
	w[2] = height - 1;
	w[3] = width - 1;
	w[4] = 0;
	w[5] = (s->stride == 0 ? 1u << x : s->stride) - 1;
}

/* -- the shader -- */

#define PVR_TILE_END_WORDS      (4 + 10 * PVR_STORES_MOST + 1)

/* an instruction that puts a number into one of the shader's three locals; the number's bits are all over it */
static inline uint32_t *
pvr_tile_end_local(uint32_t *p, uint32_t local, uint32_t number)
{
	static const uint8_t place[32] = {
		16, 14, 13, 15, 17, 18, 28, 39, 41, 44, 43, 40, 38, 37, 36, 35, 30, 29, 26, 19, 21, 24, 23, 22, 20, 27, 25, 32,
		34, 33, 49, 51
	};
	uint64_t op = 0x800004000000019cull | (uint64_t)(local & 1) << 46 | (uint64_t)(local >> 1) << 48;

	for (uint32_t i = 0; i < 32; i++) {
		op |= (uint64_t)(number >> i & 1) << place[i];
	}
	p[0] = (uint32_t)op;
	p[1] = (uint32_t)(op >> 32);
	return p + 2;
}

/* how many words were written. n: up to PVR_STORES_MOST; 0: nothing is stored, and a tile's end still wants a shader */
static inline uint32_t
pvr_tile_end(uint32_t w[PVR_TILE_END_WORDS], const struct pvr_store *store, uint32_t n)
{
	uint32_t *p = w;

	if (n > 1) {
		*p++ = 0x0000025cu;
		*p++ = 0x83800000u;
	}
	for (uint32_t i = 0; i < (n == 0 ? 1 : n); i++) {
		const struct pvr_store *s = &store[i];

		if (n == 0) {
			p = pvr_tile_end_local(p, 0, 0);
			p = pvr_tile_end_local(p, 1, 1u << 14);
			p = pvr_tile_end_local(p, 2, 0);
		} else {
			p = pvr_tile_end_local(p, 0, (uint32_t)s->va);
			p = pvr_tile_end_local(p, 1, (uint32_t)(s->va >> 32) | (uint32_t)s->pack << 15 |
			    (s->normalised ? 1u << 22 : 0) | (uint32_t)s->word << 23 | (s->averages ? 1u << 29 : 0));
			p = pvr_tile_end_local(p, 2, i << 2 | (s->halves ? 0 : 2u));
		}
		if (i != 0) {
			*p++ = 0x8000021cu;     /* the store before has taken the locals */
		}
		*p++ = i + 1 < n ? 0x000010aau : 0x000050aau;
		*p++ = 0x21000030u;
		*p++ = 0x8000000eu;
	}
	if (n > 1) {
		*p++ = 0x0000025cu;
		*p++ = 0x93800000u;
	}
	*p++ = 0x8000031cu;
	return (uint32_t)(p - w);
}

#endif /* _HAKIOS_PVR_TARGET_H_ */
