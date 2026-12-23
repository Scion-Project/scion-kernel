/* SPDX-License-Identifier: MIT-0 */
/*
 * Where a texel is, is the sum of what x, y and z add to it, and each of them owns some of the bits of that. So the next one
 * along x is found by adding 1 to a number that has x's bits only, with the other bits set for the carry to run through.
 */
#include "pvr_texels.h"

#include <string.h>

struct pvr_axes {
	uint64_t x, y, z;               /* the bits each owns, of a texel's number in its level */
};

/* counted in texels or blocks */
static uint64_t
pvr_texel_number(const struct pvr_layout *l, uint32_t level, uint32_t x, uint32_t y, uint32_t z)
{
	return (pvr_layout_texel(l, level, x * l->block_width, y * l->block_height, z) - l->level[level]) / l->bytes;
}

static struct pvr_axes
pvr_axes_of(const struct pvr_layout *l, uint32_t level)
{
	struct pvr_axes a = { 0 };

	for (uint32_t bit = 0; bit < PVR_LEVELS_MOST; bit++) {
		a.x |= pvr_texel_number(l, level, 1u << bit, 0, 0);
		a.y |= pvr_texel_number(l, level, 0, 1u << bit, 0);
		a.z |= l->deep ? pvr_texel_number(l, level, 0, 0, 1u << bit) : 0;
	}
	return a;
}

static inline uint64_t
pvr_step(uint64_t at, uint64_t bits)
{
	return (at - bits) & bits;
}

/* one row, for texels of a size the compiler knows: it is a load and a store then */
#define PVR_ROW(size) \
	for (uint32_t i = 0; i < n; i++, x = pvr_step(x, bits)) { \
		uint8_t *texel = image + x * (size); \
		if (in) { \
			memcpy(texel, row + (uint64_t)i * (size), (size)); \
		} else { \
			memcpy(row + (uint64_t)i * (size), texel, (size)); \
		} \
	}

static void
pvr_row_copy(uint8_t *image, uint64_t x, uint64_t bits, uint8_t *row, uint32_t n, uint32_t bytes, bool in)
{
	switch (bytes) {
	case 1:
		PVR_ROW(1u)
		break;
	case 2:
		PVR_ROW(2u)
		break;
	case 4:
		PVR_ROW(4u)
		break;
	case 8:
		PVR_ROW(8u)
		break;
	default:
		PVR_ROW(16u)
		break;
	}
}

void
pvr_texels_copy(const struct pvr_layout *l, uint32_t level, uint8_t *memory, const struct pvr_texel_box *box,
    const struct pvr_texel_rows *rows, bool in)
{
	const struct pvr_axes bits = pvr_axes_of(l, level);
	const uint64_t first = pvr_texel_number(l, level, box->x, box->y, box->z);
	uint64_t z = first & bits.z;

	for (uint32_t k = 0; k < box->depth; k++, z = pvr_step(z, bits.z)) {
		uint64_t y = first & bits.y;

		for (uint32_t j = 0; j < box->height; j++, y = pvr_step(y, bits.y)) {
			pvr_row_copy(memory + l->level[level] + (y + z) * l->bytes, first & bits.x, bits.x,
			    rows->at + k * rows->image + j * rows->row, box->width, l->bytes, in);
		}
	}
}
