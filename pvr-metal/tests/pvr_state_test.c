/* SPDX-License-Identifier: MIT-0 */
/* state/: the words and the places in memory that were measured, what must be refused, and that no two texels are in one
 * place. Run by tests/pvr-state-test.sh. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pvr_image.h"
#include "pvr_layout.h"
#include "pvr_sampler.h"

static unsigned checks, failed;
#define CHECK(x, name) do { checks++; if (!(x)) { failed++; printf("pvr_state_test: FAILED line %d: %s: %s\n", __LINE__, name, #x); } } while (0)

#define ADDRESS 0x8000383000ull
#define RGBA    { 0, 1, 2, 3 }

static const struct {
	enum pvr_pixel pixel;
	uint32_t word0, word4, word7;
} pixels[] = {
#include "pvr_state_pixels.h"
	/* not the vendor's: Mesa's numbers put together by hand */
	{ PVR_PIXEL_B5G5R5A1_UNORM, 0xf8022219, 0x00000100, 0x00000000 },
	{ PVR_PIXEL_A1B5G5R5_UNORM, 0xf81ab441, 0x00000000, 0x00000000 },
	{ PVR_PIXEL_A4B4G4R4_UNORM, 0xf8013441, 0x00000000, 0x00000000 },
};

static const struct {
	const char *name;
	struct pvr_image image;
	uint32_t word[PVR_IMAGE_WORDS];
} images[] = {
	{ "2D", { PVR_IMAGE_2D, PVR_PIXEL_RGBA8_UNORM, 64, 32, 1, 1, false, 1, 0, 1, 0, RGBA, ADDRESS },
	    { 0xf8060299, 0x00007c01, 0x00383000, 0x40000080 } },
	{ "odd sides", { PVR_IMAGE_2D, PVR_PIXEL_R8_UNORM, 100, 30, 1, 1, false, 1, 0, 1, 0, RGBA, ADDRESS },
	    { 0x18000b61, 0x00007403, 0x00383000, 0x40000080, 0x100 } },
	{ "sRGB", { PVR_IMAGE_2D, PVR_PIXEL_BGRA8_SRGB, 64, 32, 1, 1, false, 1, 0, 1, 0, RGBA, ADDRESS },
	    { 0xf8062219, 0x00007c01, 0x00383000, 0x40000080, 0x110 } },
	{ "swizzled", { PVR_IMAGE_2D, PVR_PIXEL_BGRA8_UNORM, 64, 32, 1, 1, false, 1, 0, 1, 0, { 3, 2, 1, 0 }, ADDRESS },
	    { 0xf8063051, 0x00007c01, 0x00383000, 0x40000080, 0x100 } },
	{ "1D", { PVR_IMAGE_1D, PVR_PIXEL_RGBA8_UNORM, 300, 1, 1, 1, false, 1, 0, 1, 0, RGBA, ADDRESS },
	    { 0x58060298, 0x00000009, 0x00383000, 0x40000080 } },
	{ "1D array", { PVR_IMAGE_1D, PVR_PIXEL_RGBA8_UNORM, 64, 1, 1, 3, true, 1, 0, 1, 0, RGBA, ADDRESS },
	    { 0xf8060298, 0x00000001, 0x00383000, 0x40020080 } },
	{ "2D array", { PVR_IMAGE_2D, PVR_PIXEL_RGBA8_UNORM, 64, 32, 1, 7, true, 1, 0, 1, 0, RGBA, ADDRESS },
	    { 0xf8060299, 0x00007c01, 0x00383000, 0x40060080 } },
	{ "cube", { PVR_IMAGE_CUBE, PVR_PIXEL_RGBA8_UNORM, 32, 32, 1, 1, false, 1, 0, 1, 0, RGBA, ADDRESS },
	    { 0xf806029b, 0x00007c00, 0x00383000, 0x40050080 } },
	{ "one cube of an array", { PVR_IMAGE_CUBE, PVR_PIXEL_RGBA8_UNORM, 32, 32, 1, 1, true, 1, 0, 1, 0, RGBA, ADDRESS },
	    { 0xf806029b, 0x00007c00, 0x00383000, 0x40000080 } },
	{ "three cubes", { PVR_IMAGE_CUBE, PVR_PIXEL_RGBA8_UNORM, 32, 32, 1, 3, true, 1, 0, 1, 0, RGBA, ADDRESS },
	    { 0xf806029b, 0x00007c00, 0x00383000, 0x40020080 } },
	{ "3D", { PVR_IMAGE_3D, PVR_PIXEL_RGBA8_UNORM, 32, 32, 8, 1, false, 1, 0, 1, 0, RGBA, ADDRESS },
	    { 0xf806029a, 0x00007c00, 0x00383000, 0x40070080 } },
	{ "3D with levels", { PVR_IMAGE_3D, PVR_PIXEL_RGBA8_UNORM, 32, 32, 8, 1, false, 6, 0, 6, 0, RGBA, ADDRESS },
	    { 0xf806029a, 0x00007c00, 0x00383000, 0x60070080, 0x1400 } },
	{ "deepest", { PVR_IMAGE_3D, PVR_PIXEL_RGBA8_UNORM, 2048, 4, 2048, 1, false, 1, 0, 1, 0, RGBA, ADDRESS },
	    { 0xf806029a, 0x00000c3f, 0x00383000, 0x47ff0080 } },
	{ "linear", { PVR_IMAGE_LINEAR, PVR_PIXEL_RGBA8_UNORM, 100, 32, 1, 1, false, 1, 0, 1, 100, RGBA, ADDRESS },
	    { 0x1806029c, 0x00007c03, 0x00383000, 0x4018c080 } },
	{ "levels 2 and 3 of 5", { PVR_IMAGE_2D, PVR_PIXEL_RGBA8_UNORM, 64, 32, 1, 1, false, 5, 2, 2, 0, RGBA, ADDRESS },
	    { 0xf8060299, 0x00007c01, 0x00383000, 0x60000080, 0x402 } },
	{ "the last level", { PVR_IMAGE_2D, PVR_PIXEL_RGBA8_UNORM, 64, 32, 1, 1, false, 5, 4, 1, 0, RGBA, ADDRESS },
	    { 0xf8060299, 0x00007c01, 0x00383000, 0x60000080, 0x004 } },
	{ "2 samples", { PVR_IMAGE_2D, PVR_PIXEL_RGBA8_UNORM, 64, 32, 1, 1, false, 1, 0, 1, 0, RGBA, ADDRESS, 1 },
	    { 0xf8060299, 0x00007c01, 0x00383000, 0x40000080, 0x040 } },
	{ "4 samples", { PVR_IMAGE_2D, PVR_PIXEL_RGBA8_UNORM, 64, 32, 1, 1, false, 1, 0, 1, 0, RGBA, ADDRESS, 2 },
	    { 0xf8060299, 0x00007c01, 0x00383000, 0x40000080, 0x080 } },
	{ "8 samples", { PVR_IMAGE_2D, PVR_PIXEL_RGBA8_UNORM, 64, 32, 1, 1, false, 1, 0, 1, 0, RGBA, ADDRESS, 3 },
	    { 0xf8060299, 0x00007c01, 0x00383000, 0x40000080, 0x0c0 } },
	{ "ASTC", { PVR_IMAGE_2D, PVR_PIXEL_ASTC_4X4, 64, 32, 1, 1, false, 1, 0, 1, 0, RGBA, ADDRESS },
	    { 0xf8310299, 0x00007c01, 0x00383000, 0x40000080, 0, 0, 0, 0x10000 } },
};

static const struct pvr_image plain = {
	PVR_IMAGE_2D, PVR_PIXEL_RGBA8_UNORM, 64, 32, 1, 1, false, 1, 0, 1, 0, RGBA, ADDRESS
};

static void
test_images(void)
{
	uint32_t word[PVR_IMAGE_WORDS];

	for (unsigned i = 0; i < sizeof(images) / sizeof(images[0]); i++) {
		CHECK(pvr_image_state(&images[i].image, word), images[i].name);
		CHECK(memcmp(word, images[i].word, sizeof(word)) == 0, images[i].name);
	}
	for (unsigned i = 0; i < sizeof(pixels) / sizeof(pixels[0]); i++) {
		struct pvr_image image = plain;
		char name[32];

		snprintf(name, sizeof(name), "pixel %u", pixels[i].pixel);
		image.pixel = pixels[i].pixel;
		CHECK(pvr_image_state(&image, word), name);
		CHECK(word[0] == pixels[i].word0 && word[4] == pixels[i].word4 && word[7] == pixels[i].word7, name);
	}
}

static void
test_images_refused(void)
{
	uint32_t word[PVR_IMAGE_WORDS] = { 1, 2, 3, 4, 5, 6, 7, 8 }, before[PVR_IMAGE_WORDS];

	memcpy(before, word, sizeof(word));
#define REFUSED(...) do { \
		struct pvr_image image = plain; \
		image.__VA_ARGS__; \
		CHECK(!pvr_image_state(&image, word) && memcmp(word, before, sizeof(word)) == 0, #__VA_ARGS__); \
	} while (0)
	REFUSED(pixel = PVR_PIXEL_NONE);
	REFUSED(pixel = PVR_PIXELS);
	REFUSED(width = 0);
	REFUSED(width = 16385);
	REFUSED(height = 16385);
	REFUSED(depth = 2);
	REFUSED(layers = 0);
	REFUSED(layers = 2);
	REFUSED(array = true, image.layers = 2049);
	REFUSED(type = PVR_IMAGE_1D);
	REFUSED(type = PVR_IMAGE_CUBE);
	REFUSED(type = PVR_IMAGE_CUBE, image.width = 32, image.array = true, image.layers = 342);
	REFUSED(type = PVR_IMAGE_3D, image.depth = 0);
	REFUSED(type = PVR_IMAGE_3D, image.depth = 2049);
	REFUSED(type = PVR_IMAGE_3D, image.array = true);
	REFUSED(type = PVR_IMAGE_LINEAR, image.stride = 63);
	REFUSED(type = PVR_IMAGE_LINEAR, image.stride = 16385);
	REFUSED(type = PVR_IMAGE_LINEAR, image.stride = 64, image.levels = 2);
	REFUSED(type = PVR_IMAGE_LINEAR, image.stride = 64, image.pixel = PVR_PIXEL_ASTC_4X4);
	REFUSED(stride = 64);
	REFUSED(levels = 0);
	REFUSED(levels = 8);
	REFUSED(first_level = 1);
	REFUSED(level_count = 0);
	REFUSED(level_count = 2);
	REFUSED(swizzle[2] = 6);
	REFUSED(address = ADDRESS + 16);
	REFUSED(address = 1ull << 40);
	REFUSED(samples_log2 = 4);
	REFUSED(samples_log2 = 2, image.address = ADDRESS + 2048);
	REFUSED(samples_log2 = 2, image.levels = 2);
	REFUSED(samples_log2 = 2, image.array = true);
	REFUSED(samples_log2 = 2, image.pixel = PVR_PIXEL_ASTC_4X4);
	REFUSED(samples_log2 = 2, image.type = PVR_IMAGE_3D);
	REFUSED(samples_log2 = 2, image.type = PVR_IMAGE_LINEAR, image.stride = 64);
#undef REFUSED
}

/* what is behind an image's own state: its levels, and before those of a cube's sides the cube */
static void
test_states_behind(void)
{
	struct pvr_image flat = plain, cube = plain, sides = plain;
	uint32_t word[PVR_IMAGE_WORDS], want[PVR_IMAGE_WORDS];

	flat.levels = 5;
	flat.first_level = 1;
	flat.level_count = 3;
	cube.type = PVR_IMAGE_CUBE;
	cube.width = cube.height = sides.width = sides.height = 32;
	cube.levels = sides.levels = 5;
	cube.first_level = 1;
	cube.level_count = 4;
	cube.array = sides.array = true;
	cube.layers = 3;
	sides.layers = 3 * 6;
	CHECK(pvr_image_states(&flat) == 3 && pvr_image_states(&cube) == 1 + 4, "how many states");
	for (uint32_t level = 0; level < 3; level++) {
		struct pvr_image from = flat;

		from.first_level = 1 + level;
		from.level_count = 3 - level;
		CHECK(pvr_image_state(&from, want) && pvr_image_state_of(&flat, level, word) && memcmp(word, want, sizeof(word)) == 0, "a level's state");
	}
	CHECK(pvr_image_state(&cube, want) && pvr_image_state_of(&cube, 0, word) && memcmp(word, want, sizeof(word)) == 0, "a cube's own state");
	for (uint32_t level = 0; level < 4; level++) {
		sides.first_level = 1 + level;
		sides.level_count = 4 - level;
		CHECK(pvr_image_state(&sides, want) && pvr_image_state_of(&cube, 1 + level, word) && memcmp(word, want, sizeof(word)) == 0, "a cube's sides");
	}
	CHECK(!pvr_image_state_of(&flat, 3, word) && !pvr_image_state_of(&cube, 5, word), "a state behind the last");
}

static const struct {
	const char *name;
	struct pvr_sampler sampler;
	uint32_t word[PVR_SAMPLER_WORDS];
} samplers[] = {
	{ "nearest", { .anisotropy = 1, .most_level = 1000 }, { 0xfe000fff, 0x0000001f } },
	{ "linear", { true, true, true, { PVR_ADDRESS_CLAMP, PVR_ADDRESS_CLAMP, PVR_ADDRESS_CLAMP }, .anisotropy = 1, .most_level = 1000 },
	    { 0xfe000fff, 0x0012551f } },
	{ "three ways outside", { .address = { PVR_ADDRESS_MIRROR, PVR_ADDRESS_BORDER, PVR_ADDRESS_MIRROR_CLAMP }, .anisotropy = 1,
	    .most_level = 1000 }, { 0xfe000fff, 0x001c201f } },
	{ "more bias", { .anisotropy = 1, .most_level = 1000, .bias = 1.5f }, { 0xfe00117f, 0x0000001f } },
	{ "less bias", { .anisotropy = 1, .most_level = 1000, .bias = -1.5f }, { 0xfe000e7f, 0x0000001f } },
	{ "levels", { .anisotropy = 1, .least_level = 1.25f, .most_level = 6.25f }, { 0x80280fff, 0x0000000c } },
	{ "level 0", { .anisotropy = 1 }, { 0x00000fff } },
	{ "anisotropy", { true, true, .anisotropy = 8, .most_level = 1000 }, { 0xfe000fff, 0x0000057f } },
	{ "compare", { .anisotropy = 1, .most_level = 1000, .compare = PVR_SAMPLER_LESS_EQUAL }, { 0xfe000fff, 0x0600001f } },
	{ "texels", { .address = { PVR_ADDRESS_CLAMP, PVR_ADDRESS_CLAMP }, .anisotropy = 1, .texels = true }, { 0x00000fff, 0x01024000 } },
	{ "white", { .address = { PVR_ADDRESS_BORDER }, .anisotropy = 1, .most_level = 1000, .border = PVR_BORDER_WHITE },
	    { 0xfe000fff, 0x0000801f, 2 } },
};

static void
test_samplers(void)
{
	static const uint32_t fetch[PVR_SAMPLER_WORDS] = { 0xfe000fff, 0x0124801f };
	uint32_t word[PVR_SAMPLER_WORDS];
	struct pvr_sampler s;

	for (unsigned i = 0; i < sizeof(samplers) / sizeof(samplers[0]); i++) {
		CHECK(pvr_sampler_state(&samplers[i].sampler, word), samplers[i].name);
		CHECK(memcmp(word, samplers[i].word, sizeof(word)) == 0, samplers[i].name);
	}
	CHECK(pvr_sampler_state(&pvr_sampler_fetch, word) && memcmp(word, fetch, sizeof(word)) == 0, "fetch");
	/* no number may reach the bits next to a field */
	s = (struct pvr_sampler){ .anisotropy = 1, .bias = INFINITY, .least_level = INFINITY, .most_level = INFINITY };
	CHECK(pvr_sampler_state(&s, word) && word[0] == 0xfffffffe && word[1] == 0x1f, "infinite");
	s = (struct pvr_sampler){ .anisotropy = 1, .bias = -INFINITY, .least_level = NAN, .most_level = -INFINITY };
	CHECK(pvr_sampler_state(&s, word) && word[0] == 0 && word[1] == 0, "less than nothing");
#define REFUSED(change) do { \
		s = samplers[1].sampler; \
		s.change; \
		CHECK(!pvr_sampler_state(&s, word), #change); \
	} while (0)
	REFUSED(anisotropy = 0);
	REFUSED(anisotropy = 3);
	REFUSED(anisotropy = 32);
	REFUSED(address[2] = 5);
	REFUSED(compare = 8);
	REFUSED(border = 3);
#undef REFUSED
}

/* measured with texels that were numbers: where each level starts, and the layer after */
static const struct {
	const char *name;
	enum pvr_pixel pixel;
	struct pvr_size size;
	bool deep;
	uint32_t levels;
	uint64_t level[7], layer;
} layouts[] = {
	{ "64 x 64", PVR_PIXEL_RGBA8_UNORM, { 64, 64, 1 }, false, 7, { 0, 0x4000, 0x5000, 0x5400, 0x5500, 0x5540, 0x5550 }, 0x5600 },
	{ "one level", PVR_PIXEL_RGBA8_UNORM, { 64, 64, 1 }, false, 1, { 0 }, 0x4000 },
	{ "16 x 16, two levels", PVR_PIXEL_RGBA8_UNORM, { 16, 16, 1 }, false, 2, { 0, 0x400 }, 0x600 },
	{ "128 x 128", PVR_PIXEL_R8_UNORM, { 128, 128, 1 }, false, 3, { 0, 0x4000, 0x5000 }, 0x5600 },
	{ "16 x 16 x 8", PVR_PIXEL_RGBA8_UNORM, { 16, 16, 8 }, true, 5, { 0, 0x2000, 0x2400, 0x2500, 0x2600 }, 0x2700 },
	{ "16 x 4 x 2", PVR_PIXEL_RGBA8_UNORM, { 16, 4, 2 }, true, 5, { 0, 0x400, 0x600, 0x700, 0x800 }, 0x900 },
	{ "2 x 2 x 16", PVR_PIXEL_RGBA8_UNORM, { 2, 2, 16 }, true, 5, { 0, 0x400, 0x600, 0x700, 0x800 }, 0x900 },
	{ "5 x 9 x 3", PVR_PIXEL_RGBA8_UNORM, { 5, 9, 3 }, true, 4, { 0, 0x800, 0xa00, 0xb00 }, 0xc00 },
	{ "ETC2", PVR_PIXEL_ETC2_RGB8, { 64, 64, 1 }, false, 7, { 0, 0x800, 0xa00, 0xa80, 0xaa0, 0xaa8, 0xab0 }, 0xb00 },
	{ "ETC2, wide", PVR_PIXEL_ETC2_RGB8, { 64, 16, 1 }, false, 7, { 0, 0x200, 0x280, 0x2a0, 0x2b0, 0x2b8, 0x2c0 }, 0x300 },
	{ "ASTC 6 x 6", PVR_PIXEL_ASTC_6X6, { 36, 36, 1 }, false, 6, { 0, 0x400, 0x500, 0x540, 0x550, 0x560 }, 0x600 },
	{ "ASTC 12 x 12", PVR_PIXEL_ASTC_12X12, { 100, 100, 1 }, false, 7, { 0, 0x1000, 0x1400, 0x1500, 0x1540, 0x1550, 0x1560 }, 0x1600 },
};

/* and where single texels are, counted in texels */
static const struct {
	struct pvr_size size;
	bool deep;
	uint32_t x, y, z;
	uint64_t at;
} texels[] = {
	{ { 16, 16, 1 }, false, 1, 0, 0, 1 }, { { 16, 16, 1 }, false, 0, 1, 0, 2 }, { { 16, 16, 1 }, false, 3, 5, 0, 0x27 },
	{ { 16, 4, 1 }, false, 4, 0, 0, 0x10 }, { { 16, 4, 1 }, false, 8, 3, 0, 0x2a }, { { 4, 16, 1 }, false, 1, 8, 0, 0x21 },
	{ { 16, 16, 16 }, true, 1, 2, 0, 9 }, { { 16, 16, 16 }, true, 0, 0, 1, 0x10 }, { { 16, 16, 16 }, true, 4, 0, 0, 0x40 },
	{ { 16, 16, 16 }, true, 0, 4, 0, 0x80 }, { { 16, 16, 16 }, true, 0, 0, 4, 0x100 }, { { 16, 16, 16 }, true, 8, 0, 3, 0x230 },
};

/* every texel of every level in a place of its own, in its level */
static void
test_layout_places(const struct pvr_layout *l, struct pvr_size size, const char *name)
{
	uint8_t *taken = calloc(1, l->layer / l->bytes + 1);
	bool good = taken != NULL;

	for (uint32_t level = 0; level < l->levels && good; level++) {
		uint32_t w = pvr_level_side(size.width, level), h = pvr_level_side(size.height, level), d = pvr_level_side(size.depth, level);

		for (uint32_t n = 0; n < w * h * d; n++) {
			uint32_t x = n % w, y = n / w % h, z = n / w / h;
			uint64_t at = pvr_layout_texel(l, level, x, y, z);

			if (at >= l->layer || at < l->level[level] || (level + 1 < l->levels && at >= l->level[level + 1])) {
				good = false;
				break;
			}
			if (x % l->block_width == 0 && y % l->block_height == 0) {
				good = good && at % l->bytes == 0 && taken[at / l->bytes]++ == 0;
			}
		}
	}
	free(taken);
	CHECK(good, name);
}

static void
test_layouts(void)
{
	struct pvr_layout l;

	for (unsigned i = 0; i < sizeof(layouts) / sizeof(layouts[0]); i++) {
		CHECK(pvr_layout_make(&l, layouts[i].pixel, layouts[i].size, layouts[i].deep, layouts[i].levels), layouts[i].name);
		CHECK(memcmp(l.level, layouts[i].level, layouts[i].levels * sizeof(l.level[0])) == 0, layouts[i].name);
		CHECK(l.layer == layouts[i].layer, layouts[i].name);
		test_layout_places(&l, layouts[i].size, layouts[i].name);
	}
	for (unsigned i = 0; i < sizeof(texels) / sizeof(texels[0]); i++) {
		char name[32];

		snprintf(name, sizeof(name), "texel %u", i);
		CHECK(pvr_layout_make(&l, PVR_PIXEL_RGBA8_UNORM, texels[i].size, texels[i].deep, 1), name);
		CHECK(pvr_layout_texel(&l, 0, texels[i].x, texels[i].y, texels[i].z) == texels[i].at * 4, name);
	}
#define REFUSED(pixel, w, h, d, deep, levels) \
	CHECK(!pvr_layout_make(&l, pixel, (struct pvr_size){ w, h, d }, deep, levels), #w " " #h " " #d " " #levels)
	REFUSED(PVR_PIXEL_NONE, 4, 4, 1, false, 1);
	REFUSED(PVR_PIXEL_R8_UNORM, 0, 4, 1, false, 1);
	REFUSED(PVR_PIXEL_R8_UNORM, 4, 0, 1, false, 1);
	REFUSED(PVR_PIXEL_R8_UNORM, 4, 4, 0, true, 1);
	REFUSED(PVR_PIXEL_R8_UNORM, 4, 4, 2, false, 1);
	REFUSED(PVR_PIXEL_R8_UNORM, 32768, 4, 1, false, 1);
	REFUSED(PVR_PIXEL_R8_UNORM, 4, 4, 1, false, 0);
	REFUSED(PVR_PIXEL_R8_UNORM, 4, 4, 1, false, 4);
#undef REFUSED
}

/* measured: colours of 2 (1 x 2), 4 (2 x 2) and 8 (2 x 4) samples need this or less */
static void
test_samples(void)
{
	CHECK(pvr_layout_samples_bytes(PVR_PIXEL_RGBA8_UNORM, 64, 32, 2) == 64 * 32 * 4 * 4, "samples: 4");
	CHECK(pvr_layout_samples_bytes(PVR_PIXEL_RGBA8_UNORM, 65, 1, 1) == 96 * 32 * 4 * 2, "samples: odd sides");
	CHECK(pvr_layout_samples_bytes(PVR_PIXEL_RGBA16_FLOAT, 16384, 16384, 3) == 16384ull * 16384 * 8 * 8, "samples: the largest");
	CHECK(pvr_layout_samples_bytes(PVR_PIXEL_NONE, 64, 64, 2) == 0, "samples: of nothing");
}

int
main(void)
{
	test_images();
	test_images_refused();
	test_states_behind();
	test_samplers();
	test_layouts();
	test_samples();
	printf("pvr_state_test: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
