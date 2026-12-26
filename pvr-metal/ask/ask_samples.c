/* SPDX-License-Identifier: MIT-0 */
/* Pictures of four samples a pixel (MM_MSAA=1): where the samples are, what is blended into them, and a picture put aside with them. */
#include "ask_work.h"

#include "mmd_abi.h"

#include <string.h>

#define SAMPLES_WIDTH   96u
#define SAMPLES_HEIGHT  80u
#define SAMPLES_LAYERS  5u              /* ASK_LAYERS in ask.metal */

static struct ask_draw
samples_draw(struct NmbBuffer *corners)
{
	static const float still[4];

	return (struct ask_draw){ .vertex = "ask_corners", .fragment = "ask_color", .corners = corners, .bytes = still, .bytes_n = 16, .primitive = ASK_TRIANGLES, .count = 3 };
}

/* a picture of four samples that is never in memory, and goes into `target` as their average */
static struct NmbRenderPassDescriptor
samples_pass(struct ask_gpu *gpu, struct NmbTexture *target)
{
	struct NmbRenderPassDescriptor pass = ask_pass_of(target, NULL);
	struct NmbTextureDescriptor t;

	mmd_texture_describe(target, &t);
	t.type = 4;
	t.samples = 4;
	t.usage = ASK_TARGET;
	pass.samples = 4;
	pass.colors[0].texture = ask_texture(gpu, &t, NULL);
	pass.colors[0].store = 2;
	pass.colors[0].resolve_texture = target;
	return pass;
}

/* where Metal's four samples are in a pixel */
static float
samples_share(float x, float y)
{
	static const float at[4][2] = { { 0.375f, 0.125f }, { 0.875f, 0.375f }, { 0.125f, 0.625f }, { 0.625f, 0.875f } };
	float n = 0;

	for (unsigned i = 0; i < 4; i++) {
		/* under the line from the upper left to the lower right corner, a little steeper than any row of samples */
		n += (y + at[i][1]) / SAMPLES_HEIGHT > (x + at[i][0]) / SAMPLES_WIDTH;
	}
	return n / 4;
}

static bool
put_samples(struct ask_gpu *gpu, struct ask_answer *a)
{
	struct NmbTexture *target = ask_target(gpu, ASK_RGBA8, SAMPLES_WIDTH, SAMPLES_HEIGHT);
	const struct ask_corner c[3] = { { { -1, 1, 0.5f, 1 }, { 1, 1, 1, 1 }, { 0 } }, { { 1, -1, 0.5f, 1 }, { 1, 1, 1, 1 }, { 0 } }, { { -1, -1, 0.5f, 1 }, { 1, 1, 1, 1 }, { 0 } } };
	struct ask_draw d = samples_draw(ask_buffer(gpu, c, sizeof(c)));
	struct NmbRenderPassDescriptor pass = samples_pass(gpu, target);
	static float is[SAMPLES_WIDTH * SAMPLES_HEIGHT], should[SAMPLES_WIDTH * SAMPLES_HEIGHT];
	const uint8_t *texels;

	memset(pass.colors[0].clear, 0, sizeof(pass.colors[0].clear));
	if (!ask_pass(gpu, &pass, &d, 1)) {
		return false;
	}
	texels = ask_texels(target);
	for (uint32_t i = 0; i < SAMPLES_WIDTH * SAMPLES_HEIGHT; i++) {
		is[i] = (float)texels[4 * i] / 255;
		should[i] = samples_share((float)(i % SAMPLES_WIDTH), (float)(i / SAMPLES_WIDTH));
	}
	ask_floats_known(a, "how much of each pixel a slanted edge leaves", -0.01f, is, should, SAMPLES_WIDTH * SAMPLES_HEIGHT);
	return true;
}

/* translucent triangles over each other in four samples, and their average */
static bool
put_four_blended(struct ask_gpu *gpu, struct ask_answer *a)
{
	struct NmbTexture *target = ask_target(gpu, ASK_BGRA8, SAMPLES_WIDTH, SAMPLES_HEIGHT);
	const struct NmbRenderPassDescriptor pass = samples_pass(gpu, target);
	struct ask_draw d[6];

	for (unsigned i = 0; i < ASK_COUNT(d); i++) {
		const float at = (float)i / 8, alpha = 0.6f;
		struct ask_corner c[3];

		for (unsigned k = 0; k < 3; k++) {
			c[k] = (struct ask_corner){ { -0.93f + at + (k == 1 ? 1.13f : 0), 0.91f - at - (k == 2 ? 1.37f : 0), 0.5f, 1 },
			    { i % 3 == 0 ? alpha : 0, i % 3 == 1 ? alpha : 0, i % 3 == 2 ? alpha : 0, alpha }, { 0 } };
		}
		d[i] = samples_draw(ask_buffer(gpu, c, sizeof(c)));
		d[i].blend = 1;
	}
	if (!ask_pass(gpu, &pass, d, ASK_COUNT(d))) {
		return false;
	}
	ask_shown(a, "six triangles", target);
	return true;
}

/* small squares that cover every sample five times, one added for each: more triangles than there is room for, so that the picture is put
 * aside, with all of its samples, and taken up again. Then every sample says whether it has five: their average would not know if two of
 * them changed places in between */
static bool
put_four_many(struct ask_gpu *gpu, struct ask_answer *a)
{
	const uint32_t wide = gpu->model ? 100 : 1080, high = gpu->model ? 70 : 2424, grid[2] = { gpu->model ? 30 : 500, gpu->model ? 25 : 1000 }, once[2] = { 1, 1 }, none = 0;
	struct NmbTexture *target = ask_target(gpu, ASK_RGBA8, wide, high);
	struct NmbRenderPassDescriptor pass = samples_pass(gpu, target);
	const struct ask_draw d = { .vertex = "ask_mosaic", .fragment = "ask_color", .bytes = grid, .bytes_n = 8, .blend = 2, .primitive = ASK_TRIANGLES, .count = 6 * grid[0] * grid[1] };
	struct ask_draw draws[SAMPLES_LAYERS + 1];
	uint32_t wrong = 0;
	const uint8_t *is;

	memset(pass.colors[0].clear, 0, sizeof(pass.colors[0].clear));
	for (uint32_t i = 0; i <= SAMPLES_LAYERS; i++) {
		draws[i] = d;
	}
	draws[SAMPLES_LAYERS].fragment = "ask_counted";
	draws[SAMPLES_LAYERS].bytes = once;
	draws[SAMPLES_LAYERS].blend = 0;
	draws[SAMPLES_LAYERS].count = 6;
	if (!ask_pass(gpu, &pass, draws, ASK_COUNT(draws))) {
		return false;
	}
	is = ask_texels(target);
	for (uint32_t i = 0; i < wide * high; i++) {
		wrong += is[4 * i] != 255;
	}
	ask_words_known(a, "pixels with a sample that has not all five", &wrong, &none, 1);
	return true;
}

static const struct ask_question samples_questions[] = {
	{ "samples", "four samples a pixel, against where Metal has them", "other shares at the edge: the samples' places; no edge at all: the resolve. MM_MSAA=1 can be the default when this is right",
	    put_samples, ASK_MSAA },
	{ "blended4", "translucent triangles in four samples", "blending does not run for every sample, or the shader has to run for each (compiler/graphics/pvr_fragment_colors.c, each_sample)", put_four_blended, ASK_MSAA },
	{ "many4", "`many` in four samples", "`many` right and this wrong: how samples lie in memory when a picture is put aside (state/pvr_image.c), or a tile's start for them", put_four_many, ASK_MSAA },
};

const struct ask_questions ask_about_samples = { samples_questions, ASK_COUNT(samples_questions) };
