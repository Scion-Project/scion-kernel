/* SPDX-License-Identifier: MIT-0 */
/* Textures (driver/image): the memory they take, where texels go in it, and the state shaders name them by. */
#include "driver_test.h"

#include "mm_image.h"
#include "mm_texels.h"
#include "pvr_formats.h"
#include "pvr_image_object.h"

#include "mm_log.h"

#include <stdlib.h>
#include <string.h>

struct test_kind {
	const char *name;
	enum { KIND_1D, KIND_2D, KIND_3D, KIND_CUBE, KIND_ARRAY } kind;
	uint32_t width, height, depth, layers, levels;
};

static const struct test_kind kinds[] = {
	{ "one side", KIND_1D, 300, 1, 1, 1, 1 },
	{ "one level", KIND_2D, 37, 21, 1, 1, 1 },
	{ "levels", KIND_2D, 67, 130, 1, 1, 8 },
	{ "wide levels", KIND_2D, 200, 3, 1, 1, 8 },
	{ "with depth", KIND_3D, 19, 9, 13, 1, 5 },
	{ "a cube", KIND_CUBE, 32, 32, 1, 6, 6 },
	{ "layers", KIND_ARRAY, 21, 34, 1, 5, 3 },
};

static const struct { uint64_t mtl; bool deep; } formats[] = {
	{ 10, true }, { 80, true }, { 115, true }, { 125, true }, { 204, false }, { 218, false },
	/* R8, BGRA8, RGBA16F, RGBA32F, ASTC 4x4 and 12x12. deep: also with one side or three */
};

/* the bytes from one row to the next for an image that is made in rows, or 0 */
static uint32_t
test_row(const struct test_kind *k, uint64_t mtl)
{
	const uint32_t bytes = k->width * pvr_pixel_info((enum pvr_pixel)pvr_format_find(mtl)->pixel)->bytes;

	return k->kind == KIND_2D && mm_image_in_rows(mtl, k->levels) ? (bytes + MM_LINEAR_ALIGN - 1) / MM_LINEAR_ALIGN * MM_LINEAR_ALIGN : 0;
}

static uint64_t
test_size(const struct test_kind *k, uint64_t mtl)
{
	switch (k->kind) {
	case KIND_3D:
		return mm_image_size_3d(mtl, k->width, k->height, k->depth, k->levels);
	case KIND_CUBE:
		return mm_image_size_cube(mtl, k->width, k->levels);
	case KIND_ARRAY:
		return mm_image_size_array(mtl, k->width, k->height, k->layers, k->levels);
	default:
		return test_row(k, mtl) != 0 ? (uint64_t)test_row(k, mtl) * k->height : mm_image_size(mtl, k->width, k->height, k->levels);
	}
}

static struct mm_image *
test_image(struct mm_device *dev, const struct test_kind *k, uint64_t mtl, uint64_t gpu)
{
	switch (k->kind) {
	case KIND_3D:
		return mm_image_new_3d(dev, mtl, k->width, k->height, k->depth, k->levels, gpu);
	case KIND_CUBE:
		return mm_image_new_cube(dev, mtl, k->width, k->levels, gpu);
	case KIND_ARRAY:
		return mm_image_new_array(dev, mtl, k->width, k->height, k->layers, k->levels, gpu);
	default:
		return mm_image_new_dim(dev, mtl, k->kind == KIND_1D, k->width, k->height, k->levels, gpu, test_row(k, mtl));
	}
}

static bool
test_same(const uint8_t *a, const uint8_t *b, uint64_t n)
{
	return memcmp(a, b, n) == 0;
}

/* a box of a level: numbers put in, looked for one by one, and taken out again */
static void
test_box(const struct mm_image *image, uint8_t *memory, uint64_t size, const struct pvr_pixel_info *info, const struct mm_image_box *box, const char *what)
{
	const uint32_t bw = info->block_width, bh = info->block_height;
	const uint32_t across = (box->width + bw - 1) / bw, down = (box->height + bh - 1) / bh;
	const uint64_t row = (uint64_t)across * info->bytes + 5, plane = row * down + 3, all = plane * box->depth;
	uint8_t *in = malloc(all), *out = malloc(all), *expect = malloc(size);
	unsigned wrong = 0;

	for (uint64_t i = 0; i < all; i++) {
		in[i] = (uint8_t)test_random();
	}
	memset(memory, 0xee, size);
	memset(expect, 0xee, size);
	memset(out, 0x11, all);
	for (uint32_t z = 0; z < box->depth; z++) {
		for (uint32_t y = 0; y < down; y++) {
			for (uint32_t x = 0; x < across; x++) {
				const uint64_t at = box->layer * image->layout.layer +
				    pvr_layout_texel(&image->layout, box->level, box->x + x * bw, box->y + y * bh, box->z + z);

				if (at + info->bytes > size) {
					wrong++;
				} else {
					memcpy(expect + at, in + z * plane + y * row + (uint64_t)x * info->bytes, info->bytes);
				}
			}
		}
	}
	test_check(wrong == 0, "a texel behind the memory of its image", wrong);
	mm_image_copy(image, memory, box, in, row, plane, true);
	test_check(wrong != 0 || test_same(memory, expect, size), what, (long)box->level);
	mm_image_copy(image, memory, box, out, row, plane, false);
	for (uint32_t z = 0; z < box->depth; z++) {
		for (uint32_t y = 0; y < down; y++) {
			test_check(test_same(out + z * plane + y * row, in + z * plane + y * row, (uint64_t)across * info->bytes) &&
			    out[z * plane + y * row + row - 1] == 0x11, "texels read back", y);
		}
	}
	free(in);
	free(out);
	free(expect);
}

static void
test_boxes(const struct mm_image *image, const struct test_kind *k, uint8_t *memory, uint64_t size, const struct pvr_pixel_info *info)
{
	for (uint32_t level = 0; level < k->levels; level++) {
		const uint32_t w = pvr_level_side(k->width, level), h = pvr_level_side(k->height, level), d = pvr_level_side(k->depth, level);
		struct mm_image_box box = { .level = level, .layer = k->layers - 1, .width = w, .height = h, .depth = d };

		test_box(image, memory, size, info, &box, "a whole level");
		box.x = w / 3 / info->block_width * info->block_width;
		box.y = h / 2 / info->block_height * info->block_height;
		box.z = d / 2;
		box.width = w - box.x;
		box.height = h - box.y;
		box.depth = d - box.z;
		test_box(image, memory, size, info, &box, "a corner of a level");
		if (info->block_width == 1 && w > 9 && h > 5) {
			box.x = 5;
			box.y = 3;
			box.width = w - 8;
			box.height = 2;
			test_box(image, memory, size, info, &box, "a piece of a level");
		}
	}
}

/* the state in memory is that of the image the core is told about, and the words name it */
static void
test_told(struct test_gpu *t, const struct mm_image *image, const struct pvr_image *is, const char *what)
{
	uint32_t want[PVR_IMAGE_WORDS];
	const uint32_t *words = pvr_fake_at(t->fake, PVR_HEAP_STATES_BASE + ((uint64_t)image->words.handle << 4), sizeof(want));

	test_check(pvr_image_state(is, want), "a test's image that cannot be", 0);
	test_check(words != NULL && memcmp(words, want, sizeof(want)) == 0, what, 0);
	test_check(image->words.size[0] == pvr_level_side(is->width, is->first_level) &&
	    image->words.size[1] == pvr_level_side(is->height, is->first_level) && image->words.size[3] == is->level_count, "the size a shader is told", 0);
}

static struct pvr_image
test_whole(const struct test_kind *k, uint64_t mtl, uint64_t gpu)
{
	static const enum pvr_image_type type[] = { PVR_IMAGE_1D, PVR_IMAGE_2D, PVR_IMAGE_3D, PVR_IMAGE_CUBE, PVR_IMAGE_2D };
	const enum pvr_pixel pixel = (enum pvr_pixel)pvr_format_find(mtl)->pixel;
	const uint32_t row = test_row(k, mtl);

	return (struct pvr_image){ .type = row != 0 ? PVR_IMAGE_LINEAR : type[k->kind], .array = k->kind == KIND_ARRAY, .pixel = pixel, .address = gpu,
		.width = k->width, .height = k->height, .depth = k->depth, .layers = k->kind == KIND_ARRAY ? k->layers : 1, .levels = k->levels,
		.level_count = k->levels, .stride = row / pvr_pixel_info(pixel)->bytes,
		.swizzle = { PVR_COMPONENT_0, PVR_COMPONENT_1, PVR_COMPONENT_2, PVR_COMPONENT_3 } };
}

/* some levels, and one layer of one level */
static void
test_views(struct test_gpu *t, const struct mm_image *image, const struct test_kind *k, const struct pvr_image *whole)
{
	struct pvr_image less = *whole;
	struct mm_image *view;

	if (k->levels > 2 && (view = mm_image_new_view(image, 0, 1, 2)) != NULL) {
		less.first_level = 1;
		less.level_count = 2;
		test_told(t, view, &less, "a view of two levels");
		mm_image_destroy(view);
	}
	if (k->layers > 1 && (view = mm_image_new_layer_view(image, k->layers - 2, 1)) != NULL) {
		less = *whole;
		less.type = PVR_IMAGE_2D;
		less.array = false;
		less.layers = less.first_level = less.level_count = 1;
		less.address += (k->layers - 2) * image->layout.layer;
		test_told(t, view, &less, "a view of a layer");
		test_check(mm_image_layer_offset(view) == (k->layers - 2) * image->layout.layer && mm_image_layers(view) == 1, "where a layer is", 0);
		mm_image_destroy(view);
	}
	test_check(mm_image_new_view(image, 0, 0, k->levels) == NULL, "a view of a level that is not there", k->levels);
	test_check(mm_image_new_layer_view(image, k->layers, 0) == NULL, "a view of a layer that is not there", k->layers);
}

static void
test_one_image(struct test_gpu *t, const struct test_kind *k, uint64_t mtl)
{
	const struct mm_gpu_ops *ops = t->fake->gpu.gpu.ops;
	const uint64_t size = test_size(k, mtl);
	struct pvr_image whole;
	struct mm_image *image;
	struct mm_bo bo;

	if (size == 0 || !ops->bo_new(t->fake, size, false, "mmd-texture", &bo)) {
		test_check(false, k->name, (long)mtl);
		return;
	}
	if ((image = test_image(t->device, k, mtl, bo.gpu)) == NULL) {
		test_check(false, k->name, (long)mtl);
		ops->bo_free(t->fake, &bo);
		return;
	}
	test_check(mm_image_ordered(image) == (test_row(k, mtl) == 0), "an image in rows, or in the core's order", (long)mtl);
	if (mm_image_ordered(image)) {
		test_boxes(image, k, bo.cpu, size, pvr_pixel_info(image->seen.pixel));
	} else {
		uint32_t width, height, row;
		uint64_t offset;

		mm_image_level(image, 0, &width, &height, &offset, &row);
		test_check(width == k->width && height == k->height && offset == 0 && row == test_row(k, mtl), "an image in rows", row);
	}
	whole = test_whole(k, mtl, bo.gpu);
	test_told(t, image, &whole, k->name);
	test_check(mm_image_levels(image) == k->levels && mm_image_layers(image) == k->layers && mm_image_gpu(image) == bo.gpu, "what an image is", (long)mtl);
	test_views(t, image, k, &whole);
	mm_image_destroy(image);
	ops->bo_free(t->fake, &bo);
}

/* BGRA8 with red and blue the other way round and no alpha */
static void
test_swizzle(struct test_gpu *t)
{
	const struct test_kind *k = &kinds[1];
	const struct mm_gpu_ops *ops = t->fake->gpu.gpu.ops;
	struct pvr_image whole;
	struct mm_image *image;
	struct mm_bo bo;

	if (!ops->bo_new(t->fake, test_size(k, 80), false, "mmd-texture", &bo) || (image = test_image(t->device, k, 80, bo.gpu)) == NULL) {
		test_check(false, "an image", 0);
		return;
	}
	whole = test_whole(k, 80, bo.gpu);
	test_check(mm_image_swizzle(image, 0x01020304), "a swizzle", 0);
	whole.swizzle[0] = PVR_COMPONENT_2;
	whole.swizzle[2] = PVR_COMPONENT_0;
	whole.swizzle[3] = PVR_COMPONENT_ONE;
	test_told(t, image, &whole, "an image seen the other way round");
	test_check(!mm_image_swizzle(image, 0x00000006), "a swizzle that is none", 0);
	test_told(t, image, &whole, "... stays as it was");
	mm_image_destroy(image);
	ops->bo_free(t->fake, &bo);
}

/* textures come and go, and their states do not pile up */
static void
test_come_and_go(struct test_gpu *t)
{
	const unsigned blocks = t->device->states.n_blocks;

	for (unsigned i = 0; i < 2 * PVR_BLOCK_SLOTS; i++) {
		mm_image_destroy(mm_image_new_levels(t->device, 80, 16, 16, 2, 0x1000, 0));
	}
	test_check(t->device->states.n_blocks == blocks, "states of textures that are gone", t->device->states.n_blocks);
}

/* a target that is only in tiles has no memory and no state; what this driver cannot make is refused by name */
static void
test_without_memory(struct test_gpu *t)
{
	const unsigned used = t->device->states.used;
	struct mm_image *image = mm_image_new(t->device, 80, 64, 64, 0, 256);

	test_check(image != NULL && !mm_image_ordered(image) && t->device->states.used == used, "an image without memory", 0);
	mm_image_destroy(image);
	test_check(mm_image_new_msaa(t->device, 80, 64, 64, 4, 0x1000) == NULL && strstr(mm_last_error(), "MM_MSAA") != NULL && mm_image_size_msaa(80, 64, 64, 4) == 0,
	    "more than one sample", 0);
	test_check(mm_image_new_levels(t->device, 160, 64, 64, 1, 0x1000, 0) == NULL, "a format of another GPU", 0);     /* PVRTC */
}

void
test_images(void)
{
	struct test_gpu t = test_open();

	for (unsigned f = 0; f < sizeof(formats) / sizeof(formats[0]); f++) {
		for (unsigned k = 0; k < sizeof(kinds) / sizeof(kinds[0]); k++) {
			if (formats[f].deep || (kinds[k].kind != KIND_3D && kinds[k].kind != KIND_1D)) {
				test_one_image(&t, &kinds[k], formats[f].mtl);
			}
		}
	}
	test_swizzle(&t);
	test_come_and_go(&t);
	test_without_memory(&t);
	test_close(&t);
}
