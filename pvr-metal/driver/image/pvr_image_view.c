/* SPDX-License-Identifier: MIT-0 */
/* Views of images, and the state shaders see an image by. */
#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "mm_log.h"

#include "pvr_device.h"
#include "pvr_image_object.h"

#define MTL_SWIZZLE_ZERO        0u
#define MTL_SWIZZLE_ONE         1u
#define MTL_SWIZZLE_RED         2u
#define MTL_SWIZZLE_ALPHA       5u

void
pvr_view_components(enum pvr_format_view view, uint8_t from[4])
{
	static const uint8_t views[][4] = {
		[PVR_VIEW_PLAIN] = { PVR_COMPONENT_0, PVR_COMPONENT_1, PVR_COMPONENT_2, PVR_COMPONENT_3 },
		[PVR_VIEW_OPAQUE] = { PVR_COMPONENT_0, PVR_COMPONENT_1, PVR_COMPONENT_2, PVR_COMPONENT_ONE },
		[PVR_VIEW_ARGB] = { PVR_COMPONENT_1, PVR_COMPONENT_2, PVR_COMPONENT_3, PVR_COMPONENT_0 },
	};

	memcpy(from, views[view], 4);
}

static void
pvr_image_components(const struct mm_image *image, uint8_t out[4])
{
	uint8_t from[4];

	pvr_view_components((enum pvr_format_view)image->format->view, from);
	for (unsigned i = 0; i < 4; i++) {
		uint32_t asks = image->swizzle != 0 ? image->swizzle >> 8 * i & 0xffu : MTL_SWIZZLE_RED + i;

		out[i] = asks == MTL_SWIZZLE_ZERO ? PVR_COMPONENT_ZERO : asks == MTL_SWIZZLE_ONE ? PVR_COMPONENT_ONE : from[asks - MTL_SWIZZLE_RED];
	}
}

struct pvr_texture_words
pvr_image_words(const struct pvr_image *i, uint64_t state)
{
	const struct pvr_pixel_info *info = pvr_pixel_info(i->pixel);

	return (struct pvr_texture_words){ .handle = pvr_handle(state),
		.size = { pvr_level_side(i->width, i->first_level), pvr_level_side(i->height, i->first_level),
		    i->type == PVR_IMAGE_3D ? pvr_level_side(i->depth, i->first_level) : i->layers, i->level_count },
		.pack = { info->pack, info->srgb != 0 } };
}

/* the states of all its levels, the image as a view that starts at each (PVR_IMAGE_HANDLES) */
static bool
pvr_image_states(const struct pvr_image *seen, uint32_t word[][PVR_IMAGE_WORDS])
{
	for (uint32_t level = 0; level < seen->level_count; level++) {
		struct pvr_image from = *seen;

		from.first_level += level;
		from.level_count -= level;
		if (!pvr_image_state(&from, word[level])) {
			return false;
		}
	}
	return true;
}

bool
pvr_image_tell(struct mm_image *image)
{
	struct pvr_image_state_slot *state;
	uint32_t word[PVR_SLOTS_IN_A_ROW][PVR_IMAGE_WORDS];
	const uint32_t levels = image->seen.level_count;

	if (image->base == 0) {
		return true;
	}
	image->seen.address = image->base + image->first_layer * image->layout.layer;
	pvr_image_components(image, image->seen.swizzle);
	static_assert(PVR_SLOT_BYTES == PVR_IMAGE_WORDS * 4u && PVR_SLOT_BYTES == PVR_IMAGE_HANDLES * 16u, "a state is a slot");
	if (levels == 0 || levels > PVR_SLOTS_IN_A_ROW || !pvr_image_states(&image->seen, word)) {
		mm_set_error(MM_DRIVER ": not supported: an image of %ux%ux%u, %u layers, %u levels, rows of %u pixels at 0x%llx", image->seen.width,
		    image->seen.height, image->seen.depth, image->seen.layers, image->seen.levels, image->seen.stride,
		    (unsigned long long)image->seen.address);
		return false;
	}
	if ((state = calloc(1, sizeof(*state))) == NULL || !pvr_slot_take(&image->device->states, levels, &state->slot)) {
		free(state);
		return false;
	}
	memcpy(state->slot.words, word, levels * sizeof(word[0]));
	state->before = image->state;
	image->state = state;
	image->words = pvr_image_words(&image->seen, state->slot.gpu);
	return true;
}

void
mm_image_destroy(struct mm_image *image)
{
	while (image != NULL && image->state != NULL) {
		struct pvr_image_state_slot *state = image->state;

		image->state = state->before;
		pvr_slot_give(&image->device->states, &state->slot);
		free(state);
	}
	free(image);
}

bool
mm_image_swizzle(struct mm_image *image, uint32_t metal)
{
	const uint32_t before = image->swizzle;

	for (unsigned i = 0; metal != 0 && i < 4; i++) {
		if ((metal >> 8 * i & 0xffu) > MTL_SWIZZLE_ALPHA) {
			mm_set_error(MM_DRIVER ": not supported: swizzle %08x (MTLTextureSwizzle is 0 to 5)", metal);
			return false;
		}
	}
	image->swizzle = metal;
	if (metal == before || pvr_image_tell(image)) {
		return true;
	}
	image->swizzle = before;
	return false;
}

/* a copy of an image that is about to see less of it */
static struct mm_image *
pvr_image_copy(const struct mm_image *of)
{
	struct mm_image *image = malloc(sizeof(*image));

	if (image == NULL) {
		mm_set_error(MM_DRIVER ": out of memory for a view of a texture");
		return NULL;
	}
	*image = *of;
	image->state = NULL;
	return image;
}

static struct mm_image *
pvr_image_told(struct mm_image *image)
{
	if (!pvr_image_tell(image)) {
		free(image);
		return NULL;
	}
	return image;
}

/* the same memory in another format: as many bytes to a texel, or it is the same format */
static bool
pvr_formats_agree(const struct pvr_format *a, const struct pvr_format *b)
{
	const struct pvr_pixel_info *x = pvr_pixel_info((enum pvr_pixel)a->pixel), *y = pvr_pixel_info((enum pvr_pixel)b->pixel);

	return a->pixel == b->pixel || (x != NULL && y != NULL && x->bytes == y->bytes && x->block_width == 1 && y->block_width == 1 &&
	    mm_zs_format_kind(a->mtl) == 0 && mm_zs_format_kind(b->mtl) == 0);
}

struct mm_image *
mm_image_new_view(const struct mm_image *of, uint64_t mtl, unsigned first_level, unsigned last_level)
{
	const struct pvr_format *format = mtl != 0 ? pvr_format_find(mtl) : of->format;
	struct mm_image *image;

	if (format == NULL || !pvr_formats_agree(format, of->format) || first_level > last_level || last_level >= of->seen.level_count) {
		mm_set_error(MM_DRIVER ": not supported: a view of levels %u to %u as format %llu of an image of %u levels as format %u", first_level,
		    last_level, (unsigned long long)mtl, of->seen.level_count, of->format->mtl);
		return NULL;
	}
	if ((image = pvr_image_copy(of)) == NULL) {
		return NULL;
	}
	image->format = format;
	image->seen.pixel = (enum pvr_pixel)format->pixel;
	image->seen.first_level += first_level;
	image->seen.level_count = last_level - first_level + 1;
	return pvr_image_told(image);
}

struct mm_image *
mm_image_new_layer_view(const struct mm_image *of, unsigned layer, unsigned level)
{
	struct mm_image *image;

	if (of->seen.type == PVR_IMAGE_3D || layer >= of->layers || level >= of->seen.level_count) {
		mm_set_error(MM_DRIVER ": not supported: a view of layer %u, level %u of an image of %u layers and %u levels", layer, level, of->layers,
		    of->seen.level_count);
		return NULL;
	}
	if ((image = pvr_image_copy(of)) == NULL) {
		return NULL;
	}
	image->seen.type = of->row != 0 ? PVR_IMAGE_LINEAR : PVR_IMAGE_2D;
	image->seen.array = false;
	image->seen.layers = image->layers = 1;
	image->first_layer += layer;
	image->seen.first_level += level;
	image->seen.level_count = 1;
	return pvr_image_told(image);
}
