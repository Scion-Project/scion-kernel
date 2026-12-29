/* SPDX-License-Identifier: MIT-0 */
/* Triangles: which pixels they have, what is told to each, and very many of them. */
#include "ask_work.h"

#include "mmd_abi.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRIANGLES_WIDTH         200u    /* seven tiles, the last not a whole one */
#define TRIANGLES_HEIGHT        70u

static struct ask_corner
corner(float x, float y, float z, float w, float red, float green, float blue, float alpha)
{
	return (struct ask_corner){ { x * w, y * w, z * w, w }, { red, green, blue, alpha }, { (x + 1) / 2, (1 - y) / 2 } };
}

/* all of the picture, as a strip */
static struct NmbBuffer *
triangles_whole(struct ask_gpu *gpu, const float color[4])
{
	struct ask_corner c[4];

	for (unsigned i = 0; i < 4; i++) {
		c[i] = corner(i & 1 ? 1 : -1, i & 2 ? -1 : 1, 0.5f, 1, color[0], color[1], color[2], color[3]);
	}
	return ask_buffer(gpu, c, sizeof(c));
}

/* one draw over what a pass is cleared to, and the picture */
static bool
triangles_drawn(struct ask_gpu *gpu, struct ask_answer *a, const char *what, uint64_t format, const struct ask_draw *d)
{
	struct NmbTexture *target = ask_target(gpu, format, TRIANGLES_WIDTH, TRIANGLES_HEIGHT);
	const struct NmbRenderPassDescriptor pass = ask_pass_of(target, NULL);

	if (!ask_pass(gpu, &pass, d, 1)) {
		return false;
	}
	ask_shown(a, what, target);
	return true;
}

/* -- */

static bool
put_clear(struct ask_gpu *gpu, struct ask_answer *a)
{
	static const uint32_t sizes[][2] = { { 1, 1 }, { 31, 33 }, { 64, 64 }, { 200, 70 }, { 1080, 2424 } };
	const unsigned n_sizes = gpu->model ? 4 : 5;

	for (unsigned i = 0; i < n_sizes; i++) {
		const uint32_t n = sizes[i][0] * sizes[i][1];
		struct NmbTexture *target = ask_target(gpu, ASK_BGRA8, sizes[i][0], sizes[i][1]);
		const struct NmbRenderPassDescriptor pass = ask_pass_of(target, NULL);
		uint32_t wrong = 0, none = 0, *is;
		char what[48];

		if (!ask_pass(gpu, &pass, NULL, 0)) {
			return false;
		}
		is = ask_texels(target);
		for (uint32_t k = 0; k < n; k++) {
			const uint8_t *p = (const uint8_t *)&is[k];

			/* 0.75, 0.5, 0.25: either way to round */
			wrong += !((p[0] | 1) == 191 && (p[1] == 127 || p[1] == 128) && (p[2] == 63 || p[2] == 64) && p[3] == 255);
		}
		snprintf(what, sizeof(what), "wrong pixels of %u x %u", sizes[i][0], sizes[i][1]);
		ask_words_known(a, what, &wrong, &none, 1);
	}
	return true;
}

static bool
put_triangle(struct ask_gpu *gpu, struct ask_answer *a)
{
	const struct ask_corner flat[3] = { corner(-0.8f, -0.7f, 0.5f, 1, 1, 0, 0, 1), corner(0.9f, -0.3f, 0.5f, 1, 0, 1, 0, 1), corner(-0.1f, 0.95f, 0.5f, 1, 0, 0, 1, 1) };
	const struct ask_corner deep[3] = { corner(-0.8f, -0.7f, 0.5f, 1, 1, 0, 0, 1), corner(0.9f, -0.3f, 0.5f, 5, 0, 1, 0, 1), corner(-0.1f, 0.95f, 0.5f, 2, 0, 0, 1, 1) };
	/* one corner behind the eye: the core has to cut it */
	const struct ask_corner behind[3] = { { { -0.8f, -0.7f, 0.5f, 1 }, { 1, 0, 0, 1 }, { 0 } }, { { 0.9f, -0.3f, 0.5f, 1 }, { 0, 1, 0, 1 }, { 0 } },
	    { { 0, 0.9f, 0.2f, -0.5f }, { 0, 0, 1, 1 }, { 0 } } };
	struct ask_draw d = { .vertex = "ask_corners", .fragment = "ask_color", .bytes = (const float[4]){ 0 }, .bytes_n = 16, .primitive = ASK_TRIANGLES, .count = 3 };

	d.corners = ask_buffer(gpu, flat, sizeof(flat));
	if (!triangles_drawn(gpu, a, "colours from corner to corner", ASK_BGRA8, &d)) {
		return false;
	}
	d.corners = ask_buffer(gpu, deep, sizeof(deep));
	if (!triangles_drawn(gpu, a, "seen from the side", ASK_BGRA8, &d)) {
		return false;
	}
	d.corners = ask_buffer(gpu, behind, sizeof(behind));
	return triangles_drawn(gpu, a, "a corner behind the eye", ASK_BGRA8, &d);
}

static bool
put_place(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { N = 300 };
	struct NmbTexture *target = ask_target(gpu, ASK_RGBA32F, N, N);
	const struct NmbRenderPassDescriptor pass = ask_pass_of(target, NULL);
	const float white[4] = { 1, 1, 1, 1 };
	const struct ask_draw d = { .vertex = "ask_corners", .fragment = "ask_place", .corners = triangles_whole(gpu, white), .bytes = (const float[4]){ 0 }, .bytes_n = 16,
	    .primitive = ASK_STRIP, .count = 4 };
	float *is, *should = calloc(4 * N * N, 4);

	if (!ask_pass(gpu, &pass, &d, 1)) {
		return false;
	}
	for (uint32_t i = 0; i < N * N; i++) {
		memcpy(should + 4 * i, (const float[4]){ (float)(i % N) + 0.5f, (float)(i / N) + 0.5f, 0.5f, 1 }, 16);
	}
	is = ask_texels(target);
	ask_floats_known(a, "x, y, depth, w of every pixel", 1e-6f, is, should, 4 * N * N);
	return true;
}

/* small squares over all of the picture, each pixel's colour one more for every triangle that has it */
static bool
triangles_mosaic(struct ask_gpu *gpu, struct ask_answer *a, const char *what, uint32_t width, uint32_t height, uint32_t across, uint32_t down, uint32_t times)
{
	const uint32_t grid[2] = { across, down }, n = width * height, none[3] = { 0, 0, 0 };
	struct NmbTexture *target = ask_target(gpu, ASK_RGBA8, width, height);
	struct NmbRenderPassDescriptor pass = ask_pass_of(target, NULL);
	const struct ask_draw d = { .vertex = "ask_mosaic", .fragment = "ask_color", .bytes = grid, .bytes_n = 8, .blend = 2, .primitive = ASK_TRIANGLES, .count = 6 * across * down };
	struct ask_draw *draws = calloc(times, sizeof(d));
	uint32_t wrong[3] = { 0 };
	const uint8_t *is;

	memset(pass.colors[0].clear, 0, sizeof(pass.colors[0].clear));
	for (uint32_t i = 0; i < times; i++) {
		draws[i] = d;
	}
	if (!ask_pass(gpu, &pass, draws, times)) {
		return false;
	}
	is = ask_texels(target);
	for (uint32_t i = 0; i < n; i++) {
		wrong[is[4 * i] == 0 ? 0 : is[4 * i] < times ? 1 : 2] += is[4 * i] != times;
	}
	ask_words_known(a, what, wrong, none, 3);
	return true;
}

static bool
put_covers(struct ask_gpu *gpu, struct ask_answer *a)
{
	return triangles_mosaic(gpu, a, "pixels with none, too few, too many: 8 x 8", 200, 70, 25, 7, 1) &&
	    triangles_mosaic(gpu, a, "... edges through the middles of pixels", 96, 48, 64, 32, 1) &&
	    triangles_mosaic(gpu, a, "... smaller than pixels", 64, 64, 128, 90, 1);
}

static bool
put_many(struct ask_gpu *gpu, struct ask_answer *a)
{
	if (gpu->model) {
		return triangles_mosaic(gpu, a, "pixels with none, too few, too many: 6 000", 200, 70, 60, 50, 1);
	}
	return triangles_mosaic(gpu, a, "pixels with none, too few, too many: 100 000", 1080, 1200, 250, 200, 1) &&
	    triangles_mosaic(gpu, a, "... 1 000 000", 1080, 2424, 500, 1000, 1) &&
	    triangles_mosaic(gpu, a, "... 2 000 000 in 200 draws", 1080, 2424, 50, 100, 200);
}

/* a fan of narrow ones about a point: the pixels at each edge are the chip's own rounding */
static bool
put_rounding(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { N = 24 };
	struct ask_corner c[3 * N];
	const struct ask_draw d = { .vertex = "ask_corners", .fragment = "ask_color", .bytes = (const float[4]){ 0 }, .bytes_n = 16, .primitive = ASK_TRIANGLES, .count = 3 * N };
	struct ask_draw with = d;

	for (unsigned i = 0; i < N; i++) {
		const float from = (float)i * 0.2617994f, to = from + 0.2f, shade = (float)(i % 5 + 1) / 5;

		c[3 * i] = corner(0.013f, 0.021f, 0.5f, 1, shade, 1 - shade, 0, 1);
		c[3 * i + 1] = corner(0.95f * cosf(from), 0.95f * sinf(from), 0.5f, 1, shade, 1 - shade, 0, 1);
		c[3 * i + 2] = corner(0.95f * cosf(to), 0.95f * sinf(to), 0.5f, 1, shade, 1 - shade, 0, 1);
	}
	with.corners = ask_buffer(gpu, c, sizeof(c));
	return triangles_drawn(gpu, a, "24 narrow triangles", ASK_BGRA8, &with);
}

/* Rectangles whose right edge is 1/1024 of a pixel further each time, from 1/32 before the middle of a pixel to 1/32 behind it: from which one
 * on they have that pixel says on what steps a corner is */
static bool
put_steps(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { N = 65, APART = 4, WIDTH = 512, HEIGHT = 8 };
	struct ask_corner c[6 * N];
	struct NmbTexture *target = ask_target(gpu, ASK_RGBA8, WIDTH, HEIGHT);
	struct NmbRenderPassDescriptor pass = ask_pass_of(target, NULL);
	struct ask_draw d = { .vertex = "ask_corners", .fragment = "ask_color", .bytes = (const float[4]){ 0 }, .bytes_n = 16, .primitive = ASK_TRIANGLES, .count = 6 * N };
	uint32_t from[2] = { N, 0 }, *is;

	for (uint32_t i = 0; i < 6 * N; i++) {
		static const uint8_t strip[6] = { 0, 1, 2, 2, 1, 3 };
		const uint32_t n = i / 6, k = strip[i % 6];
		const float x = (float)(n * APART + 1) + ((k & 1) != 0 ? 1.5f + ((float)n - 32) / 1024 : 0);

		c[i] = corner(x * 2 / WIDTH - 1, (k & 2) != 0 ? -1 : 1, 0.5f, 1, 1, 1, 1, 1);
	}
	memset(pass.colors[0].clear, 0, sizeof(pass.colors[0].clear));
	d.corners = ask_buffer(gpu, c, sizeof(c));
	if (!ask_pass(gpu, &pass, &d, 1)) {
		return false;
	}
	is = ask_texels(target);
	for (uint32_t n = 0; n < N; n++) {
		if (is[HEIGHT / 2 * WIDTH + n * APART + 2] != 0) {
			from[0] = n < from[0] ? n : from[0];
			from[1]++;
		}
	}
	free(is);
	ask_words(a, "the first edge behind the middle, and how many are", from, 2);
	return true;
}

static bool
put_numbered(struct ask_gpu *gpu, struct ask_answer *a)
{
	/* small ones, moved by what number an instance has; the second triangle of each the other way round */
	const struct ask_corner c[6] = { corner(-0.95f, 0.9f, 0.5f, 1, 1, 1, 1, 1), corner(-0.75f, 0.9f, 0.5f, 1, 1, 1, 1, 1), corner(-0.95f, 0.1f, 0.5f, 1, 1, 1, 1, 1),
	    corner(-0.95f, -0.1f, 0.5f, 1, 1, 1, 1, 1), corner(-0.95f, -0.9f, 0.5f, 1, 1, 1, 1, 1), corner(-0.75f, -0.1f, 0.5f, 1, 1, 1, 1, 1) };
	const struct ask_draw d = { .vertex = "ask_corners", .fragment = "ask_number", .corners = ask_buffer(gpu, c, sizeof(c)), .bytes = (const float[4]){ 0.25f }, .bytes_n = 16,
	    .primitive = ASK_TRIANGLES, .count = 6, .instances = 7 };

	return triangles_drawn(gpu, a, "instance, front", ASK_RGBA32F, &d);
}

static bool
put_indexed(struct ask_gpu *gpu, struct ask_answer *a)
{
	/* two strips, a number between them that starts anew */
	const uint16_t indices[] = { 0, 1, 2, 3, 0xffff, 4, 5, 6, 7 };
	struct ask_corner c[8];
	struct ask_draw d = { .vertex = "ask_corners", .fragment = "ask_color", .bytes = (const float[4]){ 0 }, .bytes_n = 16, .primitive = ASK_STRIP, .count = ASK_COUNT(indices) };

	for (unsigned i = 0; i < 8; i++) {
		const float left = i < 4 ? -0.9f : 0.1f;

		c[i] = corner(left + (i & 1 ? 0.8f : 0), i & 2 ? -0.8f : 0.8f, 0.5f, 1, i < 4, i >= 4, 0, 1);
	}
	d.corners = ask_buffer(gpu, c, sizeof(c));
	d.indices = ask_buffer(gpu, indices, sizeof(indices));
	return triangles_drawn(gpu, a, "two strips", ASK_BGRA8, &d);
}

static bool
put_points(struct ask_gpu *gpu, struct ask_answer *a)
{
	struct ask_corner c[8];
	struct ask_draw d = { .vertex = "ask_dots", .fragment = "ask_dot", .primitive = ASK_POINTS, .count = 8 };

	for (unsigned i = 0; i < 8; i++) {
		c[i] = corner(-0.85f + 0.24f * (float)i, i & 1 ? 0.4f : -0.4f, 0.5f, 1, 1, 1, (float)i / 8, 1);
		c[i].more[2] = (float)(1 + i * i);
	}
	d.corners = ask_buffer(gpu, c, sizeof(c));
	return triangles_drawn(gpu, a, "points of 1 to 50 pixels, and the place in each", ASK_RGBA32F, &d);
}

static bool
put_lines(struct ask_gpu *gpu, struct ask_answer *a)
{
	const struct ask_corner c[4] = { corner(-0.995f, 0, 0.5f, 1, 1, 1, 1, 1), corner(0.995f, 0, 0.5f, 1, 1, 1, 1, 1), corner(-0.9f, -0.9f, 0.5f, 1, 0, 1, 0, 1),
	    corner(0.9f, 0.9f, 0.5f, 1, 0, 1, 0, 1) };
	struct NmbTexture *target = ask_target(gpu, ASK_RGBA8, TRIANGLES_WIDTH, TRIANGLES_HEIGHT);
	struct NmbRenderPassDescriptor pass = ask_pass_of(target, NULL);
	const struct ask_draw d = { .vertex = "ask_corners", .fragment = "ask_color", .corners = ask_buffer(gpu, c, sizeof(c)), .bytes = (const float[4]){ 0 }, .bytes_n = 16,
	    .primitive = ASK_LINES, .count = 4 };
	uint32_t white = 0, green = 0, *is;

	memset(pass.colors[0].clear, 0, sizeof(pass.colors[0].clear));
	if (!ask_pass(gpu, &pass, &d, 1)) {
		return false;
	}
	is = ask_texels(target);
	for (uint32_t i = 0; i < TRIANGLES_WIDTH * TRIANGLES_HEIGHT; i++) {
		white += is[i] == 0xffffffffu;
		green += is[i] == 0xff00ff00u;
	}
	free(is);
	ask_says(a, "a line across has %u pixels of 199, and a slanted one %u of 180", white, green);
	ask_shown(a, "which pixels they have", target);
	return true;
}

static const struct ask_question triangles_questions[] = {
	{ "clear", "pictures in which nothing is drawn, from one pixel to the whole screen",
	    "the first picture at all: the start and the end of a tile (stream/pvr_picture.c, driver/pass/pvr_starts.c). Right but for one size: the last tiles", put_clear, 0 },
	{ "triangle", "one triangle with a colour at each corner, straight, seen from the side, and with a corner behind the eye",
	    "colours wrong and the shape right: coefficients (compiler/graphics/pvr_fragment_inputs.c). Only from the side: 1 / w. Only the last: the clipping bits", put_triangle, 0 },
	{ "place", "every pixel says where it is", "a jump at a multiple of 32: the place counts inside a tile", put_place, 0 },
	{ "covers", "small squares that cover each pixel once", "too many: which of two triangles has the pixel on their edge. None at all with small ones: a bit that drops small triangles", put_covers, 0 },
	{ "rounding", "narrow triangles against the model's own rounding", "a few pixels at the edges are the chip's right: nothing follows from them", put_rounding, 0 },
	{ "steps", "how finely a corner's place is told: edges 1/1024 of a pixel apart",
	    "34 and 31 (as here): to the nearest 1/256. 33 and 32: not rounded. 36 and 29: down to 1/256. 65 and 0: 1/16. Each is the chip's right (PVR_CORE_STEPS, tests/core)", put_steps, 0 },
	{ "numbered", "instances, and which side is in front", "the word that gives a fragment its number, or a winding the other way round", put_numbered, 0 },
	{ "indexed", "two strips in one draw, an index that starts anew between them", "one triangle too many between the two: the restart bit (stream/pvr_draw.c)", put_indexed, 0 },
	{ "points", "points of eight sizes and the place inside of each", "upside down: the direction of a point's y", put_points, 0 },
	{ "lines", "two lines, one across and one slanted", "none: the primitive's number for lines. A few beside the model's: the chip's rule is right, and tests/core/pvr_core_line.c is not",
	    put_lines, 0 },
	{ "many", "a hundred thousand to two million triangles in one picture",
	    "the memory for triangles has to grow while it draws, or the picture is drawn in parts: whose fault it is, the kernel's log says (drivers/gpu/pvr/render)", put_many, 0 },
};

const struct ask_questions ask_about_triangles = { triangles_questions, ASK_COUNT(triangles_questions) };
