/* SPDX-License-Identifier: MIT-0 */
/* Images made, and how much memory each takes. */
#include <stdlib.h>
#include <string.h>

#include "mm_log.h"
#include "mm_texels.h"

#include "pvr_device.h"
#include "pvr_image_object.h"

#define PVR_CUBE_SIDES  6u
#define PVR_MTL(format) ((unsigned long long)(format))

struct pvr_image_shape {
	enum pvr_image_type type;
	uint32_t width, height, depth, layers, levels;
	bool array;
};

/* NULL, with the error set: not one the core can have */
static const struct pvr_format *
pvr_image_format(uint64_t mtl)
{
	const struct pvr_format *format = pvr_format_find(mtl);

	if (format == NULL || format->pixel == PVR_PIXEL_NONE) {
		mm_set_error(MM_DRIVER ": not supported: a texture of format %llu: %s", PVR_MTL(mtl),
		    format != NULL && format->why != NULL ? format->why : "no pixel format this driver has heard of");
		return NULL;
	}
	return format;
}

static uint32_t
pvr_shape_layers(const struct pvr_image_shape *s)
{
	return s->type == PVR_IMAGE_CUBE ? s->layers * PVR_CUBE_SIDES : s->layers;
}

static bool
pvr_shape_layout(struct pvr_layout *layout, const struct pvr_format *format, const struct pvr_image_shape *s)
{
	if (!pvr_layout_make(layout, (enum pvr_pixel)format->pixel, (struct pvr_size){ s->width, s->height, s->depth }, s->type == PVR_IMAGE_3D,
	    s->levels)) {
		mm_set_error(MM_DRIVER ": not supported: an image of %ux%ux%u with %u levels", s->width, s->height, s->depth, s->levels);
		return false;
	}
	return true;
}

static uint64_t
pvr_shape_bytes(uint64_t mtl, const struct pvr_image_shape *shape)
{
	const struct pvr_format *format = pvr_image_format(mtl);
	struct pvr_layout layout;

	return format != NULL && pvr_shape_layout(&layout, format, shape) ? layout.layer * pvr_shape_layers(shape) : 0;
}

/* row: bytes of one, for an image in rows; else 0 */
static struct mm_image *
pvr_image_create(struct mm_device *device, uint64_t mtl, const struct pvr_image_shape *s, uint64_t base, uint32_t row)
{
	const struct pvr_format *format = pvr_image_format(mtl);
	struct mm_image *image = format != NULL ? calloc(1, sizeof(*image)) : NULL;
	uint32_t bytes = format != NULL ? pvr_pixel_info((enum pvr_pixel)format->pixel)->bytes : 0;

	if (image == NULL) {
		if (format != NULL) {
			mm_set_error(MM_DRIVER ": out of memory for a texture");
		}
		return NULL;
	}
	image->device = device;
	image->format = format;
	image->base = base;
	image->row = row;
	image->layers = pvr_shape_layers(s);
	image->seen = (struct pvr_image){ .type = row != 0 ? PVR_IMAGE_LINEAR : s->type, .pixel = (enum pvr_pixel)format->pixel,
		.width = s->width, .height = s->height, .depth = s->depth, .layers = s->layers, .array = s->array,
		.levels = s->levels, .level_count = s->levels, .stride = row / bytes };
	if (row % bytes != 0) {
		mm_set_error(MM_DRIVER ": not supported: rows of %u bytes for pixels of %u", row, bytes);
	} else if ((row != 0 || pvr_shape_layout(&image->layout, format, s)) && pvr_image_tell(image)) {
		return image;
	}
	free(image);
	return NULL;
}

bool
mm_image_in_rows(uint64_t mtl, unsigned levels)
{
	return levels <= 1 && mm_pipe_format(mtl) != PIPE_FORMAT_NONE && mm_zs_format_kind(mtl) == 0;
}

struct mm_image *
mm_image_new_dim(struct mm_device *device, uint64_t mtl, bool one_d, uint32_t width, uint32_t height, unsigned levels, uint64_t base,
    uint32_t row_pitch)
{
	const struct pvr_image_shape shape = { one_d ? PVR_IMAGE_1D : PVR_IMAGE_2D, width, height, 1, 1, levels, false };

	/* one row is a row in the core's order too, and a texture of one side has to be told as such */
	return pvr_image_create(device, mtl, &shape, base, !one_d && mm_image_in_rows(mtl, levels) ? row_pitch : 0);
}

struct mm_image *
mm_image_new_levels(struct mm_device *device, uint64_t mtl, uint32_t width, uint32_t height, unsigned levels, uint64_t base, uint32_t row_pitch)
{
	return mm_image_new_dim(device, mtl, false, width, height, levels, base, row_pitch);
}

struct mm_image *
mm_image_new(struct mm_device *device, uint64_t mtl, uint32_t width, uint32_t height, uint64_t base, uint32_t row_pitch)
{
	return mm_image_new_levels(device, mtl, width, height, 1, base, row_pitch);
}

uint64_t
mm_image_size(uint64_t mtl, uint32_t width, uint32_t height, unsigned levels)
{
	return pvr_shape_bytes(mtl, &(struct pvr_image_shape){ PVR_IMAGE_2D, width, height, 1, 1, levels, false });
}

struct mm_image *
mm_image_new_3d(struct mm_device *device, uint64_t mtl, uint32_t width, uint32_t height, uint32_t depth, unsigned levels, uint64_t base)
{
	return pvr_image_create(device, mtl, &(struct pvr_image_shape){ PVR_IMAGE_3D, width, height, depth, 1, levels, false }, base, 0);
}

uint64_t
mm_image_size_3d(uint64_t mtl, uint32_t width, uint32_t height, uint32_t depth, unsigned levels)
{
	return pvr_shape_bytes(mtl, &(struct pvr_image_shape){ PVR_IMAGE_3D, width, height, depth, 1, levels, false });
}

struct mm_image *
mm_image_new_cube(struct mm_device *device, uint64_t mtl, uint32_t side, unsigned levels, uint64_t base)
{
	return pvr_image_create(device, mtl, &(struct pvr_image_shape){ PVR_IMAGE_CUBE, side, side, 1, 1, levels, false }, base, 0);
}

uint64_t
mm_image_size_cube(uint64_t mtl, uint32_t side, unsigned levels)
{
	return pvr_shape_bytes(mtl, &(struct pvr_image_shape){ PVR_IMAGE_CUBE, side, side, 1, 1, levels, false });
}

struct mm_image *
mm_image_new_array(struct mm_device *device, uint64_t mtl, uint32_t width, uint32_t height, unsigned layers, unsigned levels, uint64_t base)
{
	return pvr_image_create(device, mtl, &(struct pvr_image_shape){ PVR_IMAGE_2D, width, height, 1, layers, levels, true }, base, 0);
}

uint64_t
mm_image_size_array(uint64_t mtl, uint32_t width, uint32_t height, unsigned layers, unsigned levels)
{
	return pvr_shape_bytes(mtl, &(struct pvr_image_shape){ PVR_IMAGE_2D, width, height, 1, layers, levels, true });
}

/* Several samples a pixel: in tiles only, whatever memory the texture has. A pass uses that for the samples while it draws, as
 * it does with its own for a texture without any (pvr_pass_targets.c); nothing is kept there from one pass to the next */
static bool
pvr_samples_allowed(unsigned samples, uint8_t *log2)
{
	if (samples <= 1 || !pvr_device_samples(samples, log2)) {
		mm_set_error(MM_DRIVER ": not supported: a texture of %u samples a pixel (MM_MSAA=1: 4)", samples);
		return false;
	}
	return true;
}

struct mm_image *
mm_image_new_msaa(struct mm_device *device, uint64_t mtl, uint32_t width, uint32_t height, unsigned samples, uint64_t base)
{
	struct mm_image *image;
	uint8_t log2;

	if (!pvr_samples_allowed(samples, &log2)) {
		return NULL;
	}
	image = mm_image_new(device, mtl, width, height, 0, 0);
	if (image != NULL) {
		image->samples = base;
	}
	return image;
}

uint64_t
mm_image_size_msaa(uint64_t mtl, uint32_t width, uint32_t height, unsigned samples)
{
	const struct pvr_format *format;
	uint8_t log2;

	if (!pvr_samples_allowed(samples, &log2) || (format = pvr_image_format(mtl)) == NULL) {
		return 0;
	}
	return pvr_layout_samples_bytes((enum pvr_pixel)format->pixel, width, height, log2);
}

/* -- not on this core, or not yet -- */

/* AFBC is a Mali's. This core has a compression of its own, which is not used yet */
uint64_t
mm_image_afbc_modifier(uint64_t mtl, uint32_t width, uint32_t height, unsigned levels)
{
	(void)mtl;
	(void)width;
	(void)height;
	(void)levels;
	return 0;
}

uint64_t
mm_image_size_afbc(uint64_t mtl, uint32_t width, uint32_t height, unsigned levels)
{
	return mm_image_afbc_modifier(mtl, width, height, levels);
}

struct mm_image *
mm_image_new_afbc(struct mm_device *device, uint64_t mtl, uint32_t width, uint32_t height, unsigned levels, uint64_t base)
{
	(void)device;
	(void)mtl;
	(void)width;
	(void)height;
	(void)levels;
	(void)base;
	return NULL;
}

bool
mm_image_is_afbc(const struct mm_image *image)
{
	(void)image;
	return false;
}

uint64_t
mm_image_afbc_zero_headers(const struct mm_image *image, void *cpu)
{
	(void)image;
	(void)cpu;
	return 0;
}
