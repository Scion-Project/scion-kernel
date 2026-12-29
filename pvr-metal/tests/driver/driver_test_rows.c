/* SPDX-License-Identifier: MIT-0 */
/* Pictures in rows as short as they can be, on the software core: iOS lays surfaces out in rows of 64 bytes, which is 64 pixels of one byte
 * and 4 of sixteen. Each is sampled from and drawn to, then loaded and drawn to again; what lies beside its pixels has to stay as it is. */
#include "driver_test_scene.h"

#include "../core/pvr_core.h"

#include <string.h>

#define ROWS_HEIGHT     37u             /* two tiles, the second not a whole one */
#define ROWS_FIRST      64u             /* bytes before the picture: it starts where nothing larger does */
#define ROWS_BESIDE     0xa5u

/* pixels that are the same once a shader has had them: halves and floats from 1 to 2, whatever bits a fraction has */
static void
rows_pixels(uint8_t *to, uint32_t row, uint32_t across, uint32_t bytes, uint64_t mtl)
{
	memset(to, ROWS_BESIDE, ROWS_FIRST + row * ROWS_HEIGHT + ROWS_FIRST);
	for (uint32_t y = 0; y < ROWS_HEIGHT; y++) {
		uint8_t *line = to + ROWS_FIRST + y * row;

		for (uint32_t i = 0; i < across * bytes; i += 4) {
			uint32_t v = test_random();

			if (mtl == 115 || mtl == 65) {          /* RGBA16Float, RG16Float */
				v = (v & 0x03ff03ff) | 0x3c003c00;
			} else if (mtl == 125) {                /* RGBA32Float */
				v = (v & 0x007fffff) | 0x3f800000;
			}
			memcpy(line + i, &v, across * bytes - i < 4 ? across * bytes - i : 4);
		}
	}
}

static void
rows_one(struct scene *s, struct pvr_core *core, uint64_t mtl, uint32_t bytes, uint32_t row)
{
	const uint32_t whole = row / bytes, across = whole - (row > 64 ? 3 : 0), all = ROWS_FIRST + row * ROWS_HEIGHT + ROWS_FIRST;
	const long at = (long)(mtl * 1000 + row);
	const struct mm_pipeline_desc made = { .vs_air = s->function[0], .fs_air = s->function[1], .color_formats = { mtl }, .attribute_count = 2,
		.attributes = { { 29, 0, 0 }, { 29, 8, 0 } }, .buffer_stride = { 16 } };
	struct mm_image *from = mm_image_new(s->gpu.device, mtl, across, ROWS_HEIGHT, s->bo[SCENE_TEXTURE].gpu + ROWS_FIRST, row);
	struct mm_image *to = mm_image_new(s->gpu.device, mtl, across, ROWS_HEIGHT, s->bo[SCENE_TARGET].gpu + ROWS_FIRST, row);
	struct mm_pipeline *pipeline = mm_pipeline_new(s->gpu.device, &made);

	CHECK(from != NULL && to != NULL && pipeline != NULL);
	rows_pixels(s->bo[SCENE_TEXTURE].cpu, row, across, bytes, mtl);
	memset(s->bo[SCENE_TARGET].cpu, ROWS_BESIDE, all);
	/* all of the picture; and then one pixel more of what is there */
	for (unsigned turn = 0; turn < 2; turn++) {
		const struct mm_pass_desc desc = { .width = across, .height = ROWS_HEIGHT,
			.colors[0] = { .image = to, .load = turn == 0 ? MM_LOAD_CLEAR : MM_LOAD_LOAD, .store = MM_STORE_STORE } };
		struct mm_pass *pass = mm_pass_begin(s->gpu.device, &desc);
		struct mm_draw draw = scene_draw(s);

		draw.pipeline = pipeline;
		draw.textures[0] = from;
		if (turn != 0) {
			draw.scissor[2] = draw.scissor[3] = 1;
		}
		CHECK(pass != NULL && mm_pass_draw(pass, &draw));
		CHECK(scene_submit(s, pass) != 0);
		mm_pass_destroy_done(pass, true);
		test_check(memcmp(s->bo[SCENE_TARGET].cpu, s->bo[SCENE_TEXTURE].cpu, all) == 0, turn == 0 ? "a picture in short rows" : "one that was loaded", at);
	}
	test_check(core->pictures != 0, "drawn by the core", at);
	mm_pipeline_destroy(pipeline);
	mm_image_destroy(from);
	mm_image_destroy(to);
}

void
test_rows_on_the_core(void)
{
	static const struct { uint64_t mtl; uint32_t bytes; } formats[] = { { 10, 1 }, { 30, 2 }, { 80, 4 }, { 65, 4 }, { 115, 8 }, { 125, 16 } };
	static const uint32_t rows[] = { 64, 128, 192, 320, 448 };
	static const float corners[16] = { -1, 1, 0, 0, 1, 1, 1, 0, -1, -1, 0, 1, 1, -1, 1, 1 };
	struct scene s;
	struct pvr_core core;

	scene_begin(&s);
	pvr_core_begin(&core, s.gpu.fake, &s.gpu.device->parts);
	memcpy((uint8_t *)s.bo[SCENE_VERTICES].cpu + 32 + 4 * 16, corners, sizeof(corners));
	memset(s.offset, 0, sizeof(s.offset));
	memcpy(s.tint, (const float[4]){ 1, 1, 1, 1 }, sizeof(s.tint));
	mm_sampler_destroy(s.sampler);
	s.sampler = mm_sampler_new(s.gpu.device, 0, 0, 0, 0);
	CHECK(s.sampler != NULL);
	for (unsigned f = 0; f < sizeof(formats) / sizeof(formats[0]); f++) {
		for (unsigned i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
			rows_one(&s, &core, formats[f].mtl, formats[f].bytes, rows[i]);
		}
	}
	pvr_core_end(&core);
	scene_end(&s);
}
