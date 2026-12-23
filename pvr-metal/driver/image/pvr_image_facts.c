/* SPDX-License-Identifier: MIT-0 */
/* What the object layer asks of an image, and its texels copied by the CPU. */
#include "pvr_image_object.h"
#include "pvr_texels.h"

#include "mm_texels.h"

bool
mm_image_is_1d(const struct mm_image *image)
{
	return image->seen.type == PVR_IMAGE_1D;
}

bool
mm_image_is_3d(const struct mm_image *image)
{
	return image->seen.type == PVR_IMAGE_3D;
}

bool
mm_image_is_cube(const struct mm_image *image)
{
	return image->seen.type == PVR_IMAGE_CUBE;
}

bool
mm_image_ordered(const struct mm_image *image)
{
	return image->row == 0 && image->base != 0;
}

unsigned
mm_image_layers(const struct mm_image *image)
{
	return image->layers;
}

unsigned
mm_image_levels(const struct mm_image *image)
{
	return image->seen.level_count;
}

uint64_t
mm_image_face_stride(const struct mm_image *image)
{
	return image->layers > 1 ? image->layout.layer : 0;
}

uint64_t
mm_image_layer_offset(const struct mm_image *image)
{
	return image->first_layer * image->layout.layer;
}

void
mm_image_level(const struct mm_image *image, unsigned level, uint32_t *width, uint32_t *height, uint64_t *offset, uint32_t *row_pitch)
{
	const uint32_t at = image->seen.first_level + level;

	if (width != NULL) {
		*width = pvr_level_side(image->seen.width, at);
	}
	if (height != NULL) {
		*height = pvr_level_side(image->seen.height, at);
	}
	if (offset != NULL) {
		*offset = image->layout.level[at];
	}
	if (row_pitch != NULL) {
		*row_pitch = image->row;
	}
}

/* a slice follows the one before it nowhere: no stride */
void
mm_image_level_3d(const struct mm_image *image, unsigned level, uint32_t *depth, uint64_t *z_stride)
{
	*depth = mm_image_is_3d(image) ? pvr_level_side(image->seen.depth, image->seen.first_level + level) : 1;
	*z_stride = 0;
}

uint64_t
mm_image_level_bytes(const struct mm_image *image, unsigned level)
{
	return pvr_layout_level_bytes(&image->layout, image->seen.first_level + level);
}

struct pvr_extent
pvr_image_extent(const struct mm_image *image)
{
	const uint64_t bytes = image->row != 0 ? (uint64_t)image->row * image->seen.height : image->layout.layer * image->layers;

	return (struct pvr_extent){ image->base != 0 ? image->base + image->first_layer * image->layout.layer : 0, bytes };
}

struct pvr_extent
pvr_image_level_extent(const struct mm_image *image, unsigned level)
{
	struct pvr_extent e = pvr_image_extent(image);

	if (e.gpu != 0 && image->row == 0) {
		e.gpu += image->layout.level[image->seen.first_level + level];
		e.bytes = mm_image_level_bytes(image, level);
	}
	return e;
}

uint64_t
mm_image_gpu(const struct mm_image *image)
{
	return image->base + image->layout.level[image->seen.first_level];
}

uint32_t
mm_image_row_pitch(const struct mm_image *image)
{
	return image->row;
}

void
mm_image_copy(const struct mm_image *image, void *memory, const struct mm_image_box *box, void *bytes, uint64_t bytes_per_row,
    uint64_t bytes_per_image, bool in)
{
	const uint32_t w = image->layout.block_width, h = image->layout.block_height;
	const struct pvr_texel_box texels = { box->x / w, box->y / h, box->z, (box->width + w - 1) / w, (box->height + h - 1) / h, box->depth };
	const struct pvr_texel_rows rows = { bytes, bytes_per_row, bytes_per_image };

	pvr_texels_copy(&image->layout, image->seen.first_level + box->level,
	    (uint8_t *)memory + (image->first_layer + box->layer) * image->layout.layer, &texels, &rows, in);
}
