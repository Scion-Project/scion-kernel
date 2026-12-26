/* SPDX-License-Identifier: MIT-0 */
/* Pictures that are really drawn: the jobs of a pass on the software core (tests/core), and then the pixels. */
#include "driver_test_scene.h"

#include "../core/pvr_core.h"

#include <math.h>
#include <string.h>

/* the scene's draw: a rectangle from a quarter to three quarters of the picture, its texture once over all of it */
static void
core_scene(struct scene *s)
{
	float *vertex = (float *)((uint8_t *)s->bo[SCENE_VERTICES].cpu + 32) + 4 * 4;
	uint8_t *texel = s->bo[SCENE_TEXTURE].cpu;

	for (unsigned i = 0; i < 4; i++) {
		const float x = (float)(i & 1), y = (float)(i >> 1);

		memcpy(vertex + 4 * i, (const float[4]){ x - 0.5f - s->offset[0], 0.5f - y - s->offset[1], x, y }, 16);
	}
	for (unsigned i = 0; i < 256; i++) {
		memcpy(texel + 4 * i, (const uint8_t[4]){ (uint8_t)(i % 16 * 16), (uint8_t)(i / 16 * 16), 200, 255 }, 4);
	}
	memcpy(s->tint, (const float[4]){ 1, 0.5f, 1, 1 }, sizeof(s->tint));
}

/* one part of a texel between its neighbours along one side: they are 16 apart, and the last one goes on for ever */
static float
core_between(float at)
{
	at = at * 16 - 0.5f;
	return 16 * (at < 0 ? 0 : at > 15 ? 15 : at);
}

static bool
core_near(const uint8_t *pixel, const float want[4])
{
	for (unsigned i = 0; i < 4; i++) {
		if (fabsf(pixel[i] - want[i]) > 1.01f) {
			return false;
		}
	}
	return true;
}

static void
core_look(const struct scene *s, const char *what)
{
	const uint8_t *target = s->bo[SCENE_TARGET].cpu;

	for (uint32_t y = 0; y < SCENE_HEIGHT; y++) {
		for (uint32_t x = 0; x < SCENE_WIDTH; x++) {
			const float u = ((float)x + 0.5f - SCENE_WIDTH / 4.0f) / (SCENE_WIDTH / 2.0f);
			const float v = ((float)y + 0.5f - SCENE_HEIGHT / 4.0f) / (SCENE_HEIGHT / 2.0f);
			/* blue, green, red, alpha */
			const float in[4] = { core_between(u), core_between(v) / 2, 200, 255 }, out[4] = { 191.25f, 127.5f, 63.75f, 255 };

			test_check(core_near(target + y * SCENE_ROW + x * 4, u >= 0 && u < 1 && v >= 0 && v < 1 ? in : out), what, y * 1000 + x);
		}
	}
}

void
test_pictures_on_the_core(void)
{
	struct scene s;
	struct pvr_core core;
	struct mm_pass *pass;
	struct mm_pass_desc desc;
	struct mm_draw draw;

	scene_begin(&s);
	pvr_core_begin(&core, s.gpu.fake, &s.gpu.device->parts);
	core_scene(&s);
	desc = scene_pass(&s);
	draw = scene_draw(&s);
	pass = mm_pass_begin(s.gpu.device, &desc);
	CHECK(pass != NULL && mm_pass_draw(pass, &draw));
	CHECK(scene_submit(&s, pass) != 0);
	core_look(&s, "a pixel of a picture that was drawn");
	CHECK(core.pictures == 1 && core.draws == 1 && core.primitives == 2);
	mm_pass_destroy_done(pass, true);
	pvr_core_end(&core);
	scene_end(&s);
}
