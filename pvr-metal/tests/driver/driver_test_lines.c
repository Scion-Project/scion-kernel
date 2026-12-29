/* SPDX-License-Identifier: MIT-0 */
/* Lines on the software core: each one by one, and one behind the other. Which pixels they have to have is found here in another way than
 * the core's own: by walking along the line in small steps, and looking which diamonds are left. */
#include "driver_test_scene.h"

#include "../core/pvr_core.h"

#include <math.h>
#include <string.h>

#define LINES_POINTS    24u
#define LINES_STEPS     64u     /* a pixel's length */
#define LINES_UNSURE    0.03f   /* pixels: this near to the side of a diamond it is not looked at */

struct lines {
	struct scene s;
	struct pvr_core core;
	float point[LINES_POINTS][4];           /* across and down in pixels, and the place in the texture */
	uint32_t seen, passed;
};

static float
lines_some(uint32_t *seed, float most)
{
	*seed = *seed * 1103515245u + 12345u;
	return (float)(*seed >> 16 & 0x7fff) / 32768.0f * most;
}

static void
lines_points(struct lines *l)
{
	float *vertex = (float *)((uint8_t *)l->s.bo[SCENE_VERTICES].cpu + 32) + 4 * 4;
	uint8_t *texel = l->s.bo[SCENE_TEXTURE].cpu;
	uint32_t seed = 27;

	for (uint32_t i = 0; i < LINES_POINTS; i++) {
		float *p = l->point[i];

		p[0] = lines_some(&seed, SCENE_WIDTH + 20) - 10;
		p[1] = lines_some(&seed, SCENE_HEIGHT + 20) - 10;
		p[2] = (float)(i & 1) * 0.8f + 0.1f;
		p[3] = lines_some(&seed, 0.8f) + 0.1f;
		if (i % 6 == 1) {
			/* short ones, and one that goes straight on */
			p[0] = l->point[i - 1][0] + lines_some(&seed, 4) - 2;
		} else if (i % 6 == 4) {
			p[1] = l->point[i - 1][1];
		}
		memcpy(vertex + 4 * i, (const float[4]){ p[0] / SCENE_WIDTH * 2 - 1 - l->s.offset[0], 1 - p[1] / SCENE_HEIGHT * 2 - l->s.offset[1],
			p[2], p[3] }, 16);
	}
	for (unsigned i = 0; i < 256; i++) {
		memcpy(texel + 4 * i, (const uint8_t[4]){ (uint8_t)(i % 16 * 16), (uint8_t)(i / 16 * 16), 200, 255 }, 4);
	}
	memcpy(l->s.tint, (const float[4]){ 1, 1, 1, 1 }, sizeof(l->s.tint));
}

enum lines_has { LINES_NO, LINES_YES, LINES_MAYBE };

/* whether the line from a to b leaves the diamond around the middle of a pixel */
static enum lines_has
lines_walk(const float a[4], const float b[4], float x, float y)
{
	const float long_ = hypotf(b[0] - a[0], b[1] - a[1]), last = fabsf(b[0] - x) + fabsf(b[1] - y);
	const uint32_t steps = (uint32_t)(long_ * LINES_STEPS) + 2;
	float least = 9;

	if (fminf(a[0], b[0]) > x + 1 || fmaxf(a[0], b[0]) < x - 1 || fminf(a[1], b[1]) > y + 1 || fmaxf(a[1], b[1]) < y - 1) {
		return LINES_NO;
	}
	for (uint32_t i = 0; i <= steps; i++) {
		const float at = (float)i / (float)steps;

		least = fminf(least, fabsf(a[0] + (b[0] - a[0]) * at - x) + fabsf(a[1] + (b[1] - a[1]) * at - y));
	}
	return fabsf(least - 0.5f) < LINES_UNSURE || fabsf(last - 0.5f) < LINES_UNSURE ? LINES_MAYBE : least < 0.5f && last > 0.5f ? LINES_YES : LINES_NO;
}

/* the texture's blue and green go from 0 to 240 in sixteen steps, and are linear between the middles of the first and last texel */
static bool
lines_color(const uint8_t *pixel, const float a[4], const float b[4], float x, float y)
{
	const float dx = b[0] - a[0], dy = b[1] - a[1], at = ((x - a[0]) * dx + (y - a[1]) * dy) / (dx * dx + dy * dy);

	for (unsigned i = 0; i < 2; i++) {
		const float in = fminf(fmaxf((a[2 + i] + (b[2 + i] - a[2 + i]) * at) * 16 - 0.5f, 0), 15);

		if (fabsf(pixel[i] - 16 * in) > 1.6f) {
			return false;
		}
	}
	return pixel[2] == 200 && pixel[3] == 255;
}

static void
lines_look(struct lines *l, uint32_t step)
{
	const uint8_t *target = l->s.bo[SCENE_TARGET].cpu;

	for (uint32_t y = 0; y < SCENE_HEIGHT; y++) {
		for (uint32_t x = 0; x < SCENE_WIDTH; x++) {
			const uint8_t *pixel = target + y * SCENE_ROW + x * 4;
			enum lines_has has = LINES_NO;
			uint32_t which = 0;

			/* the last one of them is on top */
			for (uint32_t i = 0; i + 1 < LINES_POINTS; i += step) {
				const enum lines_has one = lines_walk(l->point[i], l->point[i + 1], (float)x + 0.5f, (float)y + 0.5f);

				which = one != LINES_NO ? i : which;
				has = one != LINES_NO ? one : has;
			}
			if (has == LINES_MAYBE) {
				l->passed++;
			} else if (has == LINES_YES) {
				l->seen++;
				test_check(lines_color(pixel, l->point[which], l->point[which + 1], (float)x + 0.5f, (float)y + 0.5f), "a line's pixel", y * 1000 + x);
			} else {
				test_check(pixel[0] == 191 && pixel[1] == 128 && pixel[2] == 64, "a pixel no line has", y * 1000 + x);
			}
		}
	}
}

void
test_lines_on_the_core(void)
{
	struct lines l = { .seen = 0 };

	scene_begin(&l.s);
	pvr_core_begin(&l.core, l.s.gpu.fake, &l.s.gpu.device->parts);
	lines_points(&l);
	for (uint32_t step = 1; step <= 2; step++) {
		struct mm_pass_desc desc = scene_pass(&l.s);
		struct mm_draw draw = scene_draw(&l.s);
		struct mm_pass *pass = mm_pass_begin(l.s.gpu.device, &desc);
		const uint64_t before = l.core.primitives;

		draw.primitive = step == 1 ? MM_PRIM_LINE_STRIP : MM_PRIM_LINE;
		draw.vertex_count = LINES_POINTS;
		CHECK(pass != NULL && mm_pass_draw(pass, &draw));
		CHECK(scene_submit(&l.s, pass) != 0);
		CHECK(l.core.primitives - before == (step == 1 ? LINES_POINTS - 1 : LINES_POINTS / 2));
		lines_look(&l, step);
		mm_pass_destroy_done(pass, true);
	}
	/* what is not looked at stays little */
	test_check(l.seen > 1500 && l.passed < l.seen / 5, "lines that were seen", l.seen * 1000 + l.passed);
	pvr_core_end(&l.core);
	scene_end(&l.s);
}
