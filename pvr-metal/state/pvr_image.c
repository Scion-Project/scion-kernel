/* SPDX-License-Identifier: MIT-0 */
#include "pvr_image.h"

#include <stddef.h>
#include <string.h>

#include "pvr_state_bits.h"

/* where in the words: the bit, counted from the first word's lowest, and how many */
#define PVR_IMAGE_TYPE          0, 3
#define PVR_IMAGE_ALPHA         3, 3
#define PVR_IMAGE_BLUE          6, 3
#define PVR_IMAGE_GREEN         9, 3
#define PVR_IMAGE_RED           12, 3
#define PVR_IMAGE_CODE          15, 12
#define PVR_IMAGE_WIDTH         27, 15          /* less one, as are all the counts */
#define PVR_IMAGE_HEIGHT        42, 15
#define PVR_IMAGE_ADDRESS_LOW   64, 32
#define PVR_IMAGE_ADDRESS_HIGH  96, 8
#define PVR_IMAGE_STRIDE        110, 15
#define PVR_IMAGE_LAYERS        112, 13         /* or its depth */
#define PVR_IMAGE_MIPMAPPED     125, 1
#define PVR_IMAGE_ALWAYS        126, 1          /* not understood: set for every format there is here */
#define PVR_IMAGE_FIRST_LEVEL   128, 4
#define PVR_IMAGE_SRGB          132, 2
#define PVR_IMAGE_SAMPLES       134, 2          /* a power of two */
#define PVR_IMAGE_GROUP         136, 2
#define PVR_IMAGE_LEVELS        138, 4
#define PVR_IMAGE_ASTC          240, 1

#define PVR_SIDE_MOST           16384u
#define PVR_LAYERS_MOST         2048u
#define PVR_CUBE_SIDES          6u
#define PVR_ADDRESS_ALIGN       256u
#define PVR_LINEAR_ALIGN        16u
#define PVR_ADDRESS_BITS        40u

static bool
pvr_image_side(uint32_t side)
{
	return side != 0 && side <= PVR_SIDE_MOST;
}

static uint32_t
pvr_image_levels_most(const struct pvr_image *i)
{
	uint32_t largest = i->width > i->height ? i->width : i->height, most = 1;

	if (i->type == PVR_IMAGE_3D && i->depth > largest) {
		largest = i->depth;
	}
	while (largest >> most != 0) {
		most++;
	}
	return i->type == PVR_IMAGE_LINEAR ? 1 : most;
}

static bool
pvr_image_shape_fits(const struct pvr_image *i)
{
	uint32_t sides = i->type == PVR_IMAGE_CUBE ? PVR_CUBE_SIDES : 1u;

	if (!i->array && i->layers != 1) {
		return false;
	}
	if (!pvr_image_side(i->width) || !pvr_image_side(i->height) || i->layers == 0 || i->layers > PVR_LAYERS_MOST / sides) {
		return false;
	}
	switch (i->type) {
	case PVR_IMAGE_1D:
		return i->height == 1 && i->depth == 1 && i->stride == 0;
	case PVR_IMAGE_2D:
		return i->depth == 1 && i->stride == 0;
	case PVR_IMAGE_3D:
		return i->depth != 0 && i->depth <= PVR_LAYERS_MOST && !i->array && i->stride == 0;
	case PVR_IMAGE_CUBE:
		return i->width == i->height && i->depth == 1 && i->stride == 0;
	case PVR_IMAGE_LINEAR:
		return i->depth == 1 && !i->array && i->stride >= i->width && i->stride <= PVR_SIDE_MOST;
	}
	return false;
}

/* of several samples, what has been seen: flat, one level, one layer */
static bool
pvr_image_samples_fit(const struct pvr_image *i)
{
	return i->samples_log2 == 0 || (i->samples_log2 <= PVR_SAMPLES_LOG2_MOST && i->type == PVR_IMAGE_2D && i->levels == 1 && !i->array);
}

static uint32_t
pvr_image_align(const struct pvr_image *i)
{
	return i->type == PVR_IMAGE_LINEAR ? PVR_LINEAR_ALIGN : i->samples_log2 != 0 ? PVR_SAMPLES_ALIGN : PVR_ADDRESS_ALIGN;
}

static bool
pvr_image_fits(const struct pvr_image *i, const struct pvr_pixel_info *info)
{
	if (info == NULL || !pvr_image_shape_fits(i) || !pvr_image_samples_fit(i)) {
		return false;
	}
	if ((i->type == PVR_IMAGE_LINEAR || i->samples_log2 != 0) && info->block_width != 1) {
		return false;
	}
	for (unsigned c = 0; c < 4; c++) {
		if (i->swizzle[c] > PVR_COMPONENT_ZERO) {
			return false;
		}
	}
	return i->levels != 0 && i->levels <= pvr_image_levels_most(i) && i->first_level < i->levels && i->level_count != 0 &&
	    i->level_count <= i->levels - i->first_level && i->address % pvr_image_align(i) == 0 && i->address >> PVR_ADDRESS_BITS == 0;
}

/* a component as the shader names it, looked up in how the format has them */
static uint32_t
pvr_image_from(const struct pvr_pixel_info *info, uint8_t component)
{
	return component <= PVR_COMPONENT_3 ? info->from[component] : component;
}

/* the count next to the format's: layers, or how deep it is */
static uint32_t
pvr_image_layers(const struct pvr_image *i)
{
	switch (i->type) {
	case PVR_IMAGE_3D:
		return i->depth;
	case PVR_IMAGE_CUBE:
		return i->array ? i->layers : PVR_CUBE_SIDES;
	default:
		return i->layers;
	}
}

bool
pvr_image_state(const struct pvr_image *i, uint32_t word[PVR_IMAGE_WORDS])
{
	const struct pvr_pixel_info *info = pvr_pixel_info(i->pixel);

	if (!pvr_image_fits(i, info)) {
		return false;
	}
	memset(word, 0, PVR_IMAGE_WORDS * sizeof(word[0]));
	pvr_state_put(word, PVR_IMAGE_TYPE, i->type);
	pvr_state_put(word, PVR_IMAGE_RED, pvr_image_from(info, i->swizzle[0]));
	pvr_state_put(word, PVR_IMAGE_GREEN, pvr_image_from(info, i->swizzle[1]));
	pvr_state_put(word, PVR_IMAGE_BLUE, pvr_image_from(info, i->swizzle[2]));
	pvr_state_put(word, PVR_IMAGE_ALPHA, pvr_image_from(info, i->swizzle[3]));
	pvr_state_put(word, PVR_IMAGE_CODE, info->code);
	pvr_state_put(word, PVR_IMAGE_WIDTH, i->width - 1u);
	pvr_state_put(word, PVR_IMAGE_HEIGHT, i->height - 1u);
	pvr_state_put(word, PVR_IMAGE_ADDRESS_LOW, (uint32_t)i->address);
	pvr_state_put(word, PVR_IMAGE_ADDRESS_HIGH, (uint32_t)(i->address >> 32));
	if (i->type == PVR_IMAGE_LINEAR) {
		pvr_state_put(word, PVR_IMAGE_STRIDE, i->stride - 1u);
	} else {
		pvr_state_put(word, PVR_IMAGE_LAYERS, pvr_image_layers(i) - 1u);
	}
	pvr_state_put(word, PVR_IMAGE_MIPMAPPED, i->levels > 1);
	pvr_state_put(word, PVR_IMAGE_ALWAYS, 1);
	pvr_state_put(word, PVR_IMAGE_FIRST_LEVEL, i->first_level);
	pvr_state_put(word, PVR_IMAGE_SRGB, info->srgb);
	pvr_state_put(word, PVR_IMAGE_SAMPLES, i->samples_log2);
	pvr_state_put(word, PVR_IMAGE_GROUP, info->group);
	pvr_state_put(word, PVR_IMAGE_LEVELS, i->level_count - 1u);
	pvr_state_put(word, PVR_IMAGE_ASTC, info->astc);
	return true;
}

uint32_t
pvr_image_states(const struct pvr_image *i)
{
	return i->level_count + (i->type == PVR_IMAGE_CUBE ? PVR_IMAGE_SIDES : 0);
}

bool
pvr_image_state_of(const struct pvr_image *i, uint32_t n, uint32_t word[PVR_IMAGE_WORDS])
{
	struct pvr_image from = *i;

	if (i->type == PVR_IMAGE_CUBE && n >= PVR_IMAGE_SIDES) {
		from.type = PVR_IMAGE_2D;
		from.array = true;
		from.layers *= PVR_CUBE_SIDES;
		n -= PVR_IMAGE_SIDES;
	}
	from.first_level += n;
	from.level_count -= n;
	return n < i->level_count && pvr_image_state(&from, word);
}
