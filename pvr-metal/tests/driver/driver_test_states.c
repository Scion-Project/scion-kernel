/* SPDX-License-Identifier: MIT-0 */
/* Metal's state objects (driver/state), and what the driver says of itself. */
#include "driver_test.h"

#include "NativeMetalObjects.h"
#include "mm_image.h"
#include "mm_state.h"
#include "pvr_image_object.h"
#include "pvr_sampler.h"
#include "pvr_sampler_object.h"

#include <string.h>

static const struct mm_own_sampler plain = { .min_filter = 1, .mag_filter = 1, .mip_filter = 2, .address = { 2, 0, 3 }, .max_anisotropy = 5,
	.lod_max = 1000.0f, .normalized = true };

static bool
test_sampler_is(const struct mm_own_sampler *s, const struct pvr_sampler *want)
{
	uint32_t word[PVR_SAMPLER_WORDS], got[8];

	return pvr_sampler_state(want, word) && mm_sampler_pack(s, got) && memcmp(word, got, sizeof(word)) == 0;
}

static void
test_samplers(struct test_gpu *t)
{
	struct pvr_sampler want = { .mag_linear = true, .min_linear = true, .mip_linear = true, .anisotropy = 4, .most_level = 1000.0f,
		.address = { PVR_ADDRESS_REPEAT, PVR_ADDRESS_CLAMP, PVR_ADDRESS_MIRROR } };
	struct mm_own_sampler s = plain;
	struct mm_sampler *made;
	const uint32_t *words;
	uint32_t packed[8];

	test_check(test_sampler_is(&s, &want), "a sampler", 0);
	s.mip_filter = 0;
	want.mip_linear = false;
	want.most_level = 0.25f;
	test_check(test_sampler_is(&s, &want), "a sampler without levels", 0);
	s = plain;
	s.address[0] = 5;
	s.border_color = PVR_BORDER_WHITE;
	want = (struct pvr_sampler){ .mag_linear = true, .min_linear = true, .mip_linear = true, .anisotropy = 4, .most_level = 1000.0f,
		.address = { PVR_ADDRESS_BORDER, PVR_ADDRESS_CLAMP, PVR_ADDRESS_MIRROR }, .border = PVR_BORDER_WHITE };
	test_check(test_sampler_is(&s, &want), "a sampler with a border", 0);
	s.address[1] = 4;
	test_check(!mm_sampler_pack(&s, packed), "white and nothing around one texture", 0);
	s = plain;
	s.compare = 8;
	test_check(!mm_sampler_pack(&s, packed), "a comparison that is none", 0);
	s = plain;
	s.address[2] = 6;
	test_check(!mm_sampler_pack(&s, packed), "an address mode that is none", 0);

	made = mm_sampler_new(t->device, 1, 0, 2, 3);
	words = made != NULL ? pvr_fake_at(t->fake, PVR_HEAP_STATES_BASE + ((uint64_t)made->handle << 4), 16) : NULL;
	test_check(words != NULL && memcmp(words, mm_sampler_words(made), 16) == 0, "a sampler where its handle says", 0);
	mm_sampler_destroy(made);
}

/* what a shader finds that stores to a level: PVR_IMAGE_HANDLES on, the state of a view that starts there */
static void
test_level_states(struct test_gpu *t)
{
	struct mm_image *all = mm_image_new_levels(t->device, 70, 200, 60, 8, 0x5000000000ull, 0), *view;
	const uint32_t *first, *words;

	if (all == NULL || (view = mm_image_new_view(all, 0, 2, 6)) == NULL) {
		test_check(false, "an image with levels", 0);
		return;
	}
	first = pvr_fake_at(t->fake, PVR_HEAP_STATES_BASE + ((uint64_t)view->words.handle << 4), 5 * PVR_IMAGE_WORDS * 4u);
	for (unsigned level = 0; level < 5 && first != NULL; level++) {
		struct mm_image *from = mm_image_new_view(view, 0, level, 4);

		words = from != NULL ? pvr_fake_at(t->fake, PVR_HEAP_STATES_BASE + ((uint64_t)from->words.handle << 4), PVR_IMAGE_WORDS * 4u) : NULL;
		test_check(words != NULL && memcmp(first + level * 4u * PVR_IMAGE_HANDLES, words, PVR_IMAGE_WORDS * 4u) == 0, "the state of a level", level);
		mm_image_destroy(from);
	}
	test_check(first != NULL, "states of levels", 0);
	mm_image_destroy(view);
	mm_image_destroy(all);
}

/* and behind a cube's own state those of its sides, for texels that are asked for by number (PVR_IMAGE_SIDES) */
static void
test_cube_states(struct test_gpu *t)
{
	struct mm_image *cube = mm_image_new_cube(t->device, 70, 32, 6, 0x5000000000ull);
	const uint32_t *words = cube != NULL ? pvr_fake_at(t->fake, PVR_HEAP_STATES_BASE + ((uint64_t)cube->words.handle << 4), 7 * PVR_IMAGE_WORDS * 4u) : NULL;
	struct pvr_image sides;

	if (words == NULL) {
		test_check(false, "a cube's states", 0);
		return;
	}
	sides = cube->seen;
	sides.type = PVR_IMAGE_2D;
	sides.array = true;
	sides.layers = 6;
	for (unsigned level = 0; level < 6; level++) {
		uint32_t want[PVR_IMAGE_WORDS];

		sides.first_level = level;
		sides.level_count = 6 - level;
		test_check(pvr_image_state(&sides, want) && memcmp(words + (1 + level) * 4u * PVR_IMAGE_HANDLES, want, sizeof(want)) == 0, "the state of a cube's sides", level);
	}
	mm_image_destroy(cube);
}

static void
test_blending(void)
{
	struct NmbColorAttachment c = { .blending = 1, .write_mask = 0x9, .rgb_operation = 2, .alpha_operation = 4, .source_rgb = 4,
		.destination_rgb = 5, .source_alpha = 1, .destination_alpha = 14 };
	struct mm_blend_state b = { 0 };

	test_check(mm_blend_pack(80, &c, &b) && b.set && b.blends && b.color_mask == 0x9, "red and alpha written", b.color_mask);
	test_check(b.operation[0] == 2 && b.operation[1] == 4 && b.source[0] == 4 && b.source[1] == 1 && b.destination[0] == 5 && b.destination[1] == 14, "blending", 0);
	c.write_mask = 0x4;
	test_check(mm_blend_pack(80, &c, &b) && b.color_mask == 0x2, "green written", b.color_mask);
	c.source_alpha = 15;
	test_check(!mm_blend_pack(80, &c, &b), "a second colour's factor", 0);
}

static void
test_depth(void)
{
	struct NmbDepthStencilDescriptor d = { .compare = 3, .write = 1 };
	struct mm_depth_stencil out;

	d.front.compare = d.back.compare = 7;
	test_check(mm_depth_stencil_pack(&d, &out) && out.compare == 3 && out.writes && !out.stencil, "depth alone", 0);
	d.back.pass = 2;
	d.back.write_mask = 0xf0;
	test_check(mm_depth_stencil_pack(&d, &out) && out.stencil && out.back.passes == 2 && out.back.write_mask == 0xf0 && out.front.passes == 0, "one side's stencil", 0);
	d.front.failure = 8;
	test_check(!mm_depth_stencil_pack(&d, &out), "a stencil operation that is none", 0);
}

/* what is said of a format holds: what can be a texture can be made, with the bytes that are said */
static void
test_formats(struct test_gpu *t)
{
	unsigned textures = 0, targets = 0;

	for (uint64_t mtl = 0; mtl < 700; mtl++) {
		struct mm_format f;

		mm_format_info(mtl, &f);
		if (!f.supported || !f.texturable) {
			test_check(f.supported || mtl == 0 || f.reason != NULL, "a format that is refused without a word", (long)mtl);
			continue;
		}
		textures++;
		targets += f.render_target;
		test_check(mm_image_size(mtl, 32 * f.block_w, 32 * f.block_h, 1) == 1024ull * f.bytes_per_block, "a format's bytes", (long)mtl);
	}
	test_check(textures > 60 && targets > 25, "formats", textures);
	(void)t;
}

void
test_states(void)
{
	struct test_gpu t = test_open();

	test_samplers(&t);
	test_level_states(&t);
	test_cube_states(&t);
	test_blending();
	test_depth();
	test_formats(&t);
	test_close(&t);
}
