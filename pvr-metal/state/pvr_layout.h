/* SPDX-License-Identifier: MIT-0 */
/*
 * Where the texels of an image are in memory.
 *
 * The sides of an image, counted in texels or in blocks of a compressed format, are made powers of two; every level has
 * half of that and follows the one before without a gap. Inside a level the bits of x and y take turns, x first, until
 * the shorter side has no more. An image with depth is made of cells of 4 x 4 x 4 texels, and the bits of the cell's x, y
 * and z take turns. Layers and the sides of a cube follow each other, each with room for every level there could be.
 *
 * Source: measured. The vendor's driver was asked to copy numbered texels into images of many sizes, and the numbers
 * were looked for. What it does for images that are also compressed without loss is not here: ours are not.
 */
#ifndef PVR_LAYOUT_H
#define PVR_LAYOUT_H

#include "pvr_pixel.h"

#define PVR_LEVELS_MOST 15u
#define PVR_LAYER_ALIGN 256u    /* bytes; an image too starts at such a place */

struct pvr_size {
	uint32_t width, height, depth;          /* texels, 1 at least */
};

struct pvr_layout {
	uint32_t bytes;                         /* a texel's or a block's */
	uint32_t block_width, block_height;
	uint32_t levels;
	bool deep;                              /* cells of 4 x 4 x 4 */
	struct pvr_size log2;                   /* the powers of two level 0's sides in blocks are made */
	uint64_t level[PVR_LEVELS_MOST];        /* where each starts */
	uint64_t layer;                         /* from one layer to the next */
};

/* false: no such image */
bool pvr_layout_make(struct pvr_layout *l, enum pvr_pixel pixel, struct pvr_size size, bool deep, uint32_t levels);

/* the byte a texel starts at, or the block it is in, from the start of its layer */
uint64_t pvr_layout_texel(const struct pvr_layout *l, uint32_t level, uint32_t x, uint32_t y, uint32_t z);

/* how many bytes a level has, padding and all */
uint64_t pvr_layout_level_bytes(const struct pvr_layout *l, uint32_t level);

/* How many bytes an image of 1 << samples_log2 samples a texel needs. Where each of them is in there the core knows: nothing
 * else reads them. A colour's sides are counted in samples and then made multiples of 32, a depth's the other way round,
 * which is never less */
uint64_t pvr_layout_samples_bytes(enum pvr_pixel pixel, uint32_t width, uint32_t height, uint32_t samples_log2);

/* how large one side is in a level: half of the one before, rounded down, 1 at least */
static inline uint32_t
pvr_level_side(uint32_t side, uint32_t level)
{
	return side >> level > 1u ? side >> level : 1u;
}

#endif /* PVR_LAYOUT_H */
