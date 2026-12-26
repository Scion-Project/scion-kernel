/* SPDX-License-Identifier: MIT-0 */
/* Pixels: formats, blending, depth, slopes, and what a pass finds that another one left. */
#include "ask_work.h"

#include "mmd_abi.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PIXELS_WIDTH    96u
#define PIXELS_HEIGHT   80u

static const float pixels_still[4];

/* a rectangle as a strip; its texture's place goes from 0 to `turns` */
static struct NmbBuffer *
pixels_rectangle(struct ask_gpu *gpu, float left, float top, float right, float bottom, const float depth[2], const float color[4], float turns)
{
	struct ask_corner c[4];

	for (unsigned i = 0; i < 4; i++) {
		c[i] = (struct ask_corner){ { i & 1 ? right : left, i & 2 ? bottom : top, depth[i & 1], 1 }, { color[0], color[1], color[2], color[3] },
		    { i & 1 ? turns : 0, i & 2 ? turns : 0 } };
	}
	return ask_buffer(gpu, c, sizeof(c));
}

static struct ask_draw
pixels_draw(const char *fragment, struct NmbBuffer *corners)
{
	return (struct ask_draw){ .vertex = "ask_corners", .fragment = fragment, .corners = corners, .bytes = pixels_still, .bytes_n = 16, .primitive = ASK_STRIP, .count = 4 };
}

static const float pixels_flat[2] = { 0.5f, 0.5f };

/* -- formats and blending -- */

static bool
put_targets(struct ask_gpu *gpu, struct ask_answer *a)
{
	static const struct { const char *name; uint64_t format; } formats[] = { { "RGBA8", ASK_RGBA8 }, { "BGRA8", ASK_BGRA8 }, { "BGRA8 sRGB", ASK_BGRA8_SRGB },
	    { "RGB10A2", ASK_RGB10A2 }, { "BGR10A2", ASK_BGR10A2 }, { "RGBA16F", ASK_RGBA16F }, { "RG16F", ASK_RG16F }, { "R16F", ASK_R16F }, { "R8", ASK_R8 }, { "RG8", ASK_RG8 },
	    { "RGBA32F", ASK_RGBA32F }, { "B5G6R5", ASK_B5G6R5 }, { "BGR5A1", ASK_BGR5A1 }, { "A1BGR5", ASK_A1BGR5 }, { "ABGR4", ASK_ABGR4 } };
	const float some[4] = { 0.3f, 0.1f, 0.6f, 0.4f };

	for (unsigned i = 0; i < ASK_COUNT(formats); i++) {
		struct NmbTexture *target = ask_target(gpu, formats[i].format, PIXELS_WIDTH, PIXELS_HEIGHT);
		const struct NmbRenderPassDescriptor pass = ask_pass_of(target, NULL);
		struct ask_draw d[2];

		d[0] = pixels_draw("ask_color", pixels_rectangle(gpu, -0.7f, 0.8f, 0.3f, -0.2f, pixels_flat, some, 1));
		d[1] = pixels_draw("ask_color", pixels_rectangle(gpu, -0.2f, 0.4f, 0.8f, -0.9f, pixels_flat, some, 1));
		d[1].blend = 1;
		if (!ask_pass(gpu, &pass, d, 2)) {
			return false;
		}
		ask_shown(a, formats[i].name, target);
	}
	return true;
}

/* translucent ones on top of each other, in one draw and in many: the order they were given in has to hold */
static bool
put_blended(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { N = 12 };
	struct ask_corner c[3 * N];
	struct ask_draw d[N];

	for (unsigned i = 0; i < 3 * N; i++) {
		const float at = (float)(i / 3) / N, alpha = 0.6f;

		c[i] = (struct ask_corner){ { -0.9f + at + (i % 3 == 1 ? 1.1f : 0), 0.9f - at - (i % 3 == 2 ? 1.3f : 0), 0.5f, 1 },
		    { i / 3 % 3 == 0 ? alpha : 0, i / 3 % 3 == 1 ? alpha : 0, i / 3 % 3 == 2 ? alpha : 0, alpha }, { 0 } };
	}
	for (unsigned many = 0; many < 2; many++) {
		struct NmbTexture *target = ask_target(gpu, ASK_BGRA8, PIXELS_WIDTH, PIXELS_HEIGHT);
		const struct NmbRenderPassDescriptor pass = ask_pass_of(target, NULL);

		for (unsigned i = 0; i < (many ? N : 1); i++) {
			d[i] = pixels_draw("ask_color", ask_buffer(gpu, c + 3 * i, sizeof(c) / (many ? N : 1)));
			d[i].primitive = ASK_TRIANGLES;
			d[i].count = many ? 3 : 3 * N;
			d[i].blend = 1;
		}
		if (!ask_pass(gpu, &pass, d, many ? N : 1)) {
			return false;
		}
		ask_shown(a, many ? "twelve draws" : "twelve triangles of one draw", target);
	}
	return true;
}

static bool
put_over(struct ask_gpu *gpu, struct ask_answer *a)
{
	struct NmbTexture *target = ask_target(gpu, ASK_BGRA8, PIXELS_WIDTH, PIXELS_HEIGHT);
	const struct NmbRenderPassDescriptor pass = ask_pass_of(target, NULL);
	const float some[4] = { 0.9f, 0.2f, 0.4f, 1 };
	const struct ask_draw d[2] = { pixels_draw("ask_over", pixels_rectangle(gpu, -0.7f, 0.8f, 0.3f, -0.2f, pixels_flat, some, 1)),
	    pixels_draw("ask_over", pixels_rectangle(gpu, -0.2f, 0.4f, 0.8f, -0.9f, pixels_flat, some, 1)) };

	if (!ask_pass(gpu, &pass, d, 2)) {
		return false;
	}
	ask_shown(a, "a shader that reads its pixel", target);
	return true;
}

static bool
put_several(struct ask_gpu *gpu, struct ask_answer *a)
{
	static const uint64_t formats[3] = { ASK_BGRA8, ASK_RG16F, ASK_R8 };
	const float some[4] = { 0.9f, 0.2f, 0.4f, 0.7f };
	const struct ask_draw d = pixels_draw("ask_several", pixels_rectangle(gpu, -0.7f, 0.8f, 0.6f, -0.9f, pixels_flat, some, 1));
	struct NmbTexture *targets[3];
	struct NmbRenderPassDescriptor pass;

	for (unsigned i = 0; i < 3; i++) {
		targets[i] = ask_target(gpu, formats[i], PIXELS_WIDTH, PIXELS_HEIGHT);
	}
	pass = ask_pass_of(targets[0], NULL);
	for (unsigned i = 1; i < 3; i++) {
		pass.colors[i] = pass.colors[0];
		pass.colors[i].texture = targets[i];
	}
	if (!ask_pass(gpu, &pass, &d, 1)) {
		return false;
	}
	for (unsigned i = 0; i < 3; i++) {
		ask_shown(a, i == 0 ? "first: BGRA8" : i == 1 ? "second: RG16F" : "third: R8", targets[i]);
	}
	return true;
}

/* a second pass that starts from the picture of the first, and a third that reads it as a texture, all in one command buffer */
static bool
put_kept(struct ask_gpu *gpu, struct ask_answer *a)
{
	struct NmbTexture *first = ask_target(gpu, ASK_BGRA8, PIXELS_WIDTH, PIXELS_HEIGHT), *last = ask_target(gpu, ASK_BGRA8, PIXELS_WIDTH, PIXELS_HEIGHT);
	const float red[4] = { 1, 0, 0, 1 }, green[4] = { 0, 0.5f, 0, 0.5f }, white[4] = { 1, 1, 1, 1 };
	struct ask_draw one = pixels_draw("ask_color", pixels_rectangle(gpu, -0.7f, 0.8f, 0.3f, -0.2f, pixels_flat, red, 1));
	struct ask_draw two = pixels_draw("ask_color", pixels_rectangle(gpu, -0.2f, 0.4f, 0.8f, -0.9f, pixels_flat, green, 1));
	struct ask_draw three = pixels_draw("ask_textured", pixels_rectangle(gpu, -1, 1, 1, -1, pixels_flat, white, 1));
	struct NmbCommandBuffer *commands = mmd_command_buffer_new(gpu->queue);
	struct NmbRenderPassDescriptor pass = ask_pass_of(first, NULL), again = pass, read = ask_pass_of(last, NULL);

	again.colors[0].load = 1;
	two.blend = 1;
	three.texture = first;
	three.sampler = ask_sampler(gpu, ASK_NEAREST, 0);
	if (!ask_pass_in(gpu, commands, &pass, &one, 1) || !ask_pass_in(gpu, commands, &again, &two, 1) || !ask_pass_in(gpu, commands, &read, &three, 1) || !ask_done(commands)) {
		return false;
	}
	ask_shown(a, "drawn on what was there", first);
	ask_shown(a, "and read by the pass behind it", last);
	return true;
}

/* -- depth and stencil -- */

static const struct NmbStencil pixels_no_stencil = { .compare = ASK_ALWAYS, .read_mask = 255, .write_mask = 255 };

static bool
put_depth(struct ask_gpu *gpu, struct ask_answer *a)
{
	static const char *const names[4] = { "two that cross", "with holes", "a depth of its own", "equal to what is there" };
	static const char *const depths[4] = { "... their depth", "... the depth around the holes", "... that depth", "... the depth" };
	static const char *const fragments[4] = { "ask_color", "ask_holes", "ask_own_depth", "ask_color" };
	const struct NmbDepthStencilDescriptor less = { ASK_LESS, 1, pixels_no_stencil, pixels_no_stencil }, equal = { ASK_EQUAL, 0, pixels_no_stencil, pixels_no_stencil };
	const float up[2] = { 0.2f, 0.8f }, down[2] = { 0.8f, 0.2f }, red[4] = { 1, 0, 0, 1 }, green[4] = { 0, 1, 0, 1 };

	for (unsigned i = 0; i < 4; i++) {
		struct NmbTexture *target = ask_target(gpu, ASK_BGRA8, PIXELS_WIDTH, PIXELS_HEIGHT), *depth = ask_target(gpu, ASK_DEPTH32F, PIXELS_WIDTH, PIXELS_HEIGHT);
		const struct NmbRenderPassDescriptor pass = ask_pass_of(target, depth);
		struct ask_draw d[2] = { pixels_draw(fragments[i], pixels_rectangle(gpu, -0.8f, 0.8f, 0.7f, -0.7f, up, red, 1)),
		    pixels_draw("ask_color", pixels_rectangle(gpu, -0.6f, 0.6f, 0.9f, -0.9f, i == 3 ? up : down, green, 1)) };

		if (i == 3) {
			d[1].corners = d[0].corners;
			d[1].fragment = "ask_over";
		}
		d[0].depth = &less;
		d[1].depth = i == 3 ? &equal : &less;
		if (!ask_pass(gpu, &pass, d, 2)) {
			return false;
		}
		ask_shown(a, names[i], target);
		ask_shown(a, depths[i], depth);
	}
	return true;
}

static bool
put_stencil(struct ask_gpu *gpu, struct ask_answer *a)
{
	/* the first one puts its number where it is seen; the second only draws where that number is, and counts one up */
	const struct NmbStencil put = { .compare = ASK_ALWAYS, .pass = 2, .read_mask = 255, .write_mask = 255 };
	const struct NmbStencil only = { .compare = ASK_EQUAL, .failure = 0, .pass = 3, .read_mask = 255, .write_mask = 255 };
	const struct NmbDepthStencilDescriptor first = { ASK_ALWAYS, 0, put, put }, second = { ASK_ALWAYS, 0, only, only };
	const float red[4] = { 1, 0, 0, 1 }, green[4] = { 0, 1, 0, 1 };
	struct NmbTexture *target = ask_target(gpu, ASK_BGRA8, PIXELS_WIDTH, PIXELS_HEIGHT), *stencil = ask_target(gpu, ASK_STENCIL8, PIXELS_WIDTH, PIXELS_HEIGHT);
	struct NmbRenderPassDescriptor pass = ask_pass_of(target, NULL);
	static uint32_t words[PIXELS_WIDTH * PIXELS_HEIGHT];
	const uint8_t *is;
	struct ask_draw d[2] = { pixels_draw("ask_holes", pixels_rectangle(gpu, -0.8f, 0.8f, 0.7f, -0.7f, pixels_flat, red, 1)),
	    pixels_draw("ask_color", pixels_rectangle(gpu, -0.6f, 0.6f, 0.9f, -0.9f, pixels_flat, green, 1)) };

	pass.stencil = (struct NmbPassAttachment){ .texture = stencil, .load = 2, .store = 1, .clear = { 3 } };
	d[0].depth = &first;
	d[1].depth = &second;
	d[0].stencil = d[1].stencil = 7;
	if (!ask_pass(gpu, &pass, d, 2)) {
		return false;
	}
	ask_shown(a, "only where the first one is", target);
	is = ask_texels(stencil);
	for (uint32_t i = 0; i < PIXELS_WIDTH * PIXELS_HEIGHT; i++) {
		words[i] = is[i];
	}
	ask_words(a, "... the numbers", words, PIXELS_WIDTH * PIXELS_HEIGHT);
	return true;
}

/* -- slopes -- */

static bool
put_slopes(struct ask_gpu *gpu, struct ask_answer *a)
{
	const float white[4] = { 1, 1, 1, 1 };

	for (unsigned some = 0; some < 2; some++) {
		struct NmbTexture *target = ask_target(gpu, ASK_RGBA32F, PIXELS_WIDTH, PIXELS_HEIGHT);
		const struct NmbRenderPassDescriptor pass = ask_pass_of(target, NULL);
		const struct ask_draw d = pixels_draw(some ? "ask_slopes_of_some" : "ask_slopes", pixels_rectangle(gpu, -0.83f, 0.77f, 0.71f, -0.69f, pixels_flat, white, 3));

		if (!ask_pass(gpu, &pass, &d, 1)) {
			return false;
		}
		ask_shown(a, some ? "after half of the pixels ended" : "across a rectangle", target);
	}
	return true;
}

/* narrow bands side by side whose place grows in one and stands still in the next, as CoreAnimation draws the soft edge of a layer */
static bool
put_bands(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { BANDS = 12 };
	struct NmbTexture *target = ask_target(gpu, ASK_RGBA32F, PIXELS_WIDTH, PIXELS_HEIGHT);
	const struct NmbRenderPassDescriptor pass = ask_pass_of(target, NULL);
	struct ask_corner c[2 * (BANDS + 1)] = { 0 };
	struct ask_draw d = pixels_draw("ask_slopes", NULL);

	for (unsigned i = 0; i < ASK_COUNT(c); i++) {
		const float across = (float)(i / 2) / BANDS * 0.7f - 0.6f;

		/* a little slanted: every place an edge can have in a group of four pixels */
		memcpy(c[i].at, (const float[4]){ across + (i & 1 ? 0.23f : 0), i & 1 ? -0.9f : 0.9f, 0.5f, 1 }, 16);
		c[i].more[0] = c[i].more[1] = (float)((i / 2 + 1) / 2);
	}
	d.corners = ask_buffer(gpu, c, sizeof(c));
	d.count = ASK_COUNT(c);
	if (!ask_pass(gpu, &pass, &d, 1)) {
		return false;
	}
	ask_shown(a, "slopes in narrow bands", target);
	return true;
}

static bool
put_textured(struct ask_gpu *gpu, struct ask_answer *a)
{
	struct NmbTextureDescriptor t = ask_describe(ASK_2D, ASK_RGBA8, 64, 64, ASK_READ);
	struct NmbTexture *target = ask_target(gpu, ASK_BGRA8, PIXELS_WIDTH, PIXELS_HEIGHT);
	const struct NmbRenderPassDescriptor pass = ask_pass_of(target, NULL);
	const float white[4] = { 1, 1, 1, 1 };
	struct ask_draw d = pixels_draw("ask_textured", pixels_rectangle(gpu, -1, 1, 1, -1, pixels_flat, white, 9));
	static uint32_t texels[64 * 64 * 2];
	uint32_t *to = texels;

	/* a colour of its own for each level, with a pattern in it */
	t.levels = 7;
	for (uint32_t level = 0; level < 7; level++) {
		for (uint32_t i = 0; i < 4096u >> 2 * level; i++) {
			*to++ = 0xff000000u | level * 40 | ((i ^ i >> (6 - level)) & 1 ? 0xa00000u : 0x3000u);
		}
	}
	d.texture = ask_texture(gpu, &t, texels);
	d.sampler = ask_sampler(gpu, ASK_LINEAR, ASK_LINEAR_MIP);
	/* leaning back: nearer and further in one picture */
	((struct ask_corner *)ask_bytes_of(d.corners))[0].at[3] = 4;
	((struct ask_corner *)ask_bytes_of(d.corners))[1].at[3] = 4;
	if (!ask_pass(gpu, &pass, &d, 1)) {
		return false;
	}
	ask_shown(a, "the level the slope asks for", target);
	return true;
}

/* -- who sees it -- */

/* pictures in rows of any 64 bytes, starting at any 64, as the interface has them for small layers: read by a kernel, and drawn to */
static bool
put_rows(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { HIGH = 40, START = 64, MOST = 80 };
	static const uint32_t sizes[][2] = { { 16, 64 }, { 13, 64 }, { 32, 128 }, { 48, 192 }, { 33, 192 }, { 80, 320 } };       /* pixels, bytes a row */
	const float white[4] = { 1, 1, 1, 1 };
	static uint32_t texels[START / 4 + MOST * HIGH + 16], at[MOST * HIGH][4];
	static float should[4 * MOST * HIGH];

	for (unsigned i = 0; i < ASK_COUNT(sizes); i++) {
		const uint32_t wide = sizes[i][0], row = sizes[i][1] / 4, n = wide * HIGH, all = START / 4 + row * HIGH + 16;
		const struct NmbTextureDescriptor t = ask_describe(ASK_2D, ASK_RGBA8, wide, HIGH, ASK_TARGET | ASK_READ);
		struct NmbBuffer *memory, *out = ask_buffer(gpu, NULL, 16 * n);
		uint32_t beside = 0, none = 0, *is;
		struct NmbTexture *texture;
		struct ask_kernel k = { .name = "ask_texels", .threads = { n } };
		struct ask_draw d = pixels_draw("ask_place_shown", pixels_rectangle(gpu, -1, 1, 1, -1, pixels_flat, white, 1));
		char what[48];

		for (uint32_t w = 0; w < all; w++) {
			texels[w] = 0xff000000u | w * 0x10305u;
		}
		for (uint32_t p = 0; p < n; p++) {
			const uint32_t texel = texels[START / 4 + p / wide * row + p % wide];

			memcpy(at[p], (const uint32_t[4]){ p % wide, p / wide, 0, 0 }, 16);
			for (unsigned c = 0; c < 4; c++) {
				should[4 * p + c] = (float)(texel >> 8 * c & 255) / 255;
			}
		}
		memory = ask_buffer(gpu, texels, 4 * all);
		texture = mmd_texture_new_on_buffer(memory, &t, START, 4 * row, true);
		k.buffers[0] = ask_buffer(gpu, at, 16 * n);
		k.buffers[1] = out;
		k.textures[0] = texture;
		if (texture == NULL || !ask_kernel(gpu, &k)) {
			return false;
		}
		snprintf(what, sizeof(what), "%u pixels, rows of %u bytes: read", wide, 4 * row);
		ask_floats_known(a, what, 1e-6f, ask_bytes_of(out), should, 4 * n);

		const struct NmbRenderPassDescriptor pass = ask_pass_of(texture, NULL);

		if (!ask_pass(gpu, &pass, &d, 1)) {
			return false;
		}
		snprintf(what, sizeof(what), "%u pixels, rows of %u bytes: drawn to", wide, 4 * row);
		ask_shown(a, what, texture);
		/* and nothing before it, behind it, or at the ends of its rows */
		is = ask_bytes_of(memory);
		for (uint32_t w = 0; w < all; w++) {
			const uint32_t in = w - START / 4;

			beside += (w < START / 4 || in >= row * HIGH || in % row >= wide) && is[w] != texels[w];
		}
		snprintf(what, sizeof(what), "%u, %u: words beside it that changed", wide, 4 * row);
		ask_words_known(a, what, &beside, &none, 1);
	}
	return true;
}

/* a picture in a buffer's memory, as a surface is: the CPU looks as soon as the job is over */
static bool
put_shown(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { SIDE = 256 };
	const uint32_t rounds = gpu->model ? 3 : 100, none = 0;
	const struct NmbTextureDescriptor t = ask_describe(ASK_2D, ASK_RGBA8, SIDE, SIDE, ASK_TARGET | ASK_READ);
	struct NmbBuffer *memory = ask_buffer(gpu, NULL, 4 * SIDE * SIDE);
	struct NmbTexture *target = mmd_texture_new_on_buffer(memory, &t, 0, 4 * SIDE, true);
	const uint8_t *is = ask_bytes_of(memory);
	uint32_t old = 0;

	if (target == NULL) {
		return false;
	}
	for (uint32_t r = 0; r < rounds; r++) {
		struct NmbRenderPassDescriptor pass = ask_pass_of(target, NULL);

		pass.colors[0].clear[0] = (r * 40 % 256) / 255.0;
		if (!ask_pass(gpu, &pass, NULL, 0)) {
			return false;
		}
		for (uint32_t i = 0; i < SIDE * SIDE; i++) {
			old += abs((int)is[4 * i] - (int)(r * 40 % 256)) > 1;
		}
	}
	ask_words_known(a, "pixels that were not the new ones", &old, &none, 1);
	return true;
}

static const struct ask_question pixels_questions[] = {
	{ "targets", "each format a target may have, cleared, drawn over and blended", "one format: how a pixel is packed at a tile's end (state/pvr_pixel.c). sRGB too dark: blended after it was packed",
	    put_targets, 0 },
	{ "shown", "a hundred pictures in memory like a surface's, looked at by the CPU at once", "old pixels: the picture was in the GPU's cache. The kernel has to write it back (step 11's line)", put_shown, 0 },
	{ "rows", "pictures in rows of 64, 128, 192 and 320 bytes, starting at 64, read and drawn to",
	    "only the 320 or the 128 right: the chip's rows or starts are coarser, and MM_LINEAR_ALIGN has to say so (state/pvr_image.c, stream/pvr_picture.c)", put_rows, 0 },
	{ "blended", "twelve translucent triangles on top of each other, in one draw and in twelve",
	    "one draw wrong and twelve right: triangles of a draw are merged, and blending needs the bit against it too (0x200 in a fragment's record, stream/pvr_draw.c)", put_blended, 0 },
	{ "over", "a shader that reads the pixel it writes", "the second one sees what is under the first: the same bit, or the wait before a pixel is read", put_over, 0 },
	{ "several", "three targets of three formats", "the second or third is shifted: how much of a pixel's storage each has (compiler/graphics/pvr_storage.c)", put_several, 0 },
	{ "kept", "a pass on top of another one's picture, and one that reads it", "the clear colour instead: the tile's start does not load; old pixels: the wait between two passes", put_kept, 0 },
	{ "depth", "triangles that cross, that have holes, that give a depth of their own",
	    "holes that hide what is behind them: depth is written before the shader says so. A depth of its own ignored: the fragment's record (stream/pvr_draw.c)", put_depth, 0 },
	{ "stencil", "a stencil that is written, compared and counted", "the operations' numbers (stream/pvr_draw.c), or where the stencil lies in its image", put_stencil, 0 },
	{ "slopes", "how a value changes from pixel to pixel, with all pixels there and with half of them",
	    "the second one only: a pixel that ended does not help its neighbours any more; discards have to wait until the slopes are read", put_slopes, 0 },
	{ "bands", "slopes in narrow bands that touch each other",
	    "only pixels at the edges: the chip takes the slope from the neighbour's triangle, as Apple's does. Every pixel: its groups of four", put_bands, 0 },
	{ "textured", "a texture that gets smaller to the back, its level chosen by the slope", "one level off: Metal's and the chip's level for the same slope", put_textured, 0 },
};

const struct ask_questions ask_about_pixels = { pixels_questions, ASK_COUNT(pixels_questions) };
