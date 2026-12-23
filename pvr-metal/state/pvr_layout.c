/* SPDX-License-Identifier: MIT-0 */
#include "pvr_layout.h"

#include <string.h>

#define PVR_CELL_LOG2   2u      /* a cell's side is 4 texels, of which there are 64 */
#define PVR_CELL_TEXELS 64u
#define PVR_SAMPLES_SIDE 32u    /* an image of several samples has sides of a multiple of it */

/* the power of two a number needs */
static uint32_t
pvr_log2_up(uint32_t n)
{
	uint32_t log2 = 0;

	while (log2 < 31u && (1u << log2) < n) {
		log2++;
	}
	return log2;
}

static uint32_t
pvr_less(uint32_t from, uint32_t by)
{
	return from > by ? from - by : 0;
}

/* the sides of a level as powers of two. Of a deep image in cells, of which every level has one at least */
static struct pvr_size
pvr_layout_sides(const struct pvr_layout *l, uint32_t level)
{
	uint32_t off = level + (l->deep ? PVR_CELL_LOG2 : 0);

	return (struct pvr_size){ pvr_less(l->log2.width, off), pvr_less(l->log2.height, off), pvr_less(l->log2.depth, off) };
}

uint64_t
pvr_layout_level_bytes(const struct pvr_layout *l, uint32_t level)
{
	struct pvr_size side = pvr_layout_sides(l, level);

	return ((uint64_t)l->bytes * (l->deep ? PVR_CELL_TEXELS : 1u)) << (side.width + side.height + side.depth);
}

bool
pvr_layout_make(struct pvr_layout *l, enum pvr_pixel pixel, struct pvr_size size, bool deep, uint32_t levels)
{
	const struct pvr_pixel_info *info = pvr_pixel_info(pixel);
	uint32_t largest = size.width > size.height ? size.width : size.height, most = 1;
	uint64_t at = 0;

	memset(l, 0, sizeof(*l));
	largest = size.depth > largest ? size.depth : largest;
	if (info == NULL || size.width == 0 || size.height == 0 || size.depth == 0 || largest >= 1u << PVR_LEVELS_MOST ||
	    (!deep && size.depth != 1)) {
		return false;
	}
	while (largest >> most != 0) {
		most++;
	}
	if (levels == 0 || levels > most) {
		return false;
	}
	l->bytes = info->bytes;
	l->block_width = info->block_width;
	l->block_height = info->block_height;
	l->levels = levels;
	l->deep = deep;
	l->log2.width = pvr_log2_up((size.width + info->block_width - 1u) / info->block_width);
	l->log2.height = pvr_log2_up((size.height + info->block_height - 1u) / info->block_height);
	l->log2.depth = pvr_log2_up(size.depth);
	/* room for one level, or for all there could be */
	for (uint32_t i = 0; i < (levels == 1 ? 1 : most); i++) {
		l->level[i] = at;
		at += pvr_layout_level_bytes(l, i);
	}
	l->layer = (at + PVR_LAYER_ALIGN - 1u) & ~(uint64_t)(PVR_LAYER_ALIGN - 1u);
	return true;
}

/* the bits of up to three numbers, taking turns as long as each has some */
static uint64_t
pvr_layout_turns(const uint32_t value[3], const uint32_t bits[3])
{
	uint64_t at = 0;
	unsigned to = 0;

	for (unsigned bit = 0; bit < 32; bit++) {
		for (unsigned axis = 0; axis < 3; axis++) {
			if (bit < bits[axis]) {
				at |= (uint64_t)(value[axis] >> bit & 1u) << to++;
			}
		}
	}
	return at;
}

uint64_t
pvr_layout_texel(const struct pvr_layout *l, uint32_t level, uint32_t x, uint32_t y, uint32_t z)
{
	struct pvr_size side = pvr_layout_sides(l, level);
	const uint32_t bits[3] = { side.width, side.height, side.depth };
	uint32_t at[3] = { x / l->block_width, y / l->block_height, z };
	uint64_t texel = 0;

	if (l->deep) {
		texel = (at[0] & 1u) | (at[1] & 1u) << 1 | (at[0] & 2u) << 1 | (at[1] & 2u) << 2 | (at[2] & 3u) << 4;
		for (unsigned axis = 0; axis < 3; axis++) {
			at[axis] >>= PVR_CELL_LOG2;
		}
	}
	return l->level[level] + (pvr_layout_turns(at, bits) * (l->deep ? PVR_CELL_TEXELS : 1u) + texel) * l->bytes;
}

uint64_t
pvr_layout_samples_bytes(enum pvr_pixel pixel, uint32_t width, uint32_t height, uint32_t samples_log2)
{
	const uint64_t across = ((uint64_t)width + PVR_SAMPLES_SIDE - 1u) & ~(uint64_t)(PVR_SAMPLES_SIDE - 1u);
	const uint64_t down = ((uint64_t)height + PVR_SAMPLES_SIDE - 1u) & ~(uint64_t)(PVR_SAMPLES_SIDE - 1u);
	const struct pvr_pixel_info *info = pvr_pixel_info(pixel);

	return info != NULL ? across * down * info->bytes << samples_log2 : 0;
}
