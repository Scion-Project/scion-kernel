/* SPDX-License-Identifier: MIT-0 */
/* Textures: what a texel is, what is between texels, at edges and behind them, and who sees a new one. */
#include "ask_work.h"

#include "compare_case.h"
#include "mmd_abi.h"
#include "util/half_float.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* -- something to look at: the same for the same texture -- */

static uint32_t
textures_some(uint32_t i)
{
	i = (i ^ 61) ^ i >> 16;
	i *= 9;
	i = (i ^ i >> 4) * 0x27d4eb2d;
	return i ^ i >> 15;
}

static void *
textures_filling(const struct NmbTextureDescriptor *t)
{
	const uint64_t n = compare_place(t, compare_layers(t), 0);
	uint8_t *all = calloc(1, n);

	for (uint64_t i = 0; i < n / 4; i++) {
		const uint32_t some = textures_some((uint32_t)i);
		const float real = (float)(some % 4096) / 1024.0f - 1;

		switch (t->format) {
		case ASK_RGBA16F: case ASK_RG16F:
			((uint16_t *)all)[2 * i] = _mesa_float_to_half(real);
			((uint16_t *)all)[2 * i + 1] = _mesa_float_to_half((float)(some >> 12 & 1023) / 512.0f);
			break;
		case ASK_R32F: case ASK_RGBA32F: case ASK_DEPTH32F:
			((float *)all)[i] = t->format == ASK_DEPTH32F ? (float)(some % 1000) / 999 : real;
			break;
		default:
			((uint32_t *)all)[i] = some;
		}
	}
	return all;
}

static struct NmbTexture *
textures_filled(struct ask_gpu *gpu, uint64_t type, uint64_t format, uint64_t width, uint64_t height, uint64_t levels, uint64_t layers)
{
	struct NmbTextureDescriptor t = ask_describe(type, format, width, height, ASK_READ);

	t.levels = levels;
	*(type == ASK_3D ? &t.depth : &t.array_length) = layers;
	return ask_texture(gpu, &t, textures_filling(&t));
}

/* one of the kernels that go through a list of places. `each`: words of four floats that one place gives */
static bool
textures_look(struct ask_gpu *gpu, struct ask_answer *a, const char *what, const char *name, struct NmbTexture *texture, struct NmbSampler *sampler, const void *places,
    uint32_t n, float near, uint32_t each)
{
	struct NmbBuffer *out = ask_buffer(gpu, NULL, 16ull * n * each);
	const struct ask_kernel k = { .name = name, .buffers = { ask_buffer(gpu, places, 16ull * n), out }, .textures = { texture }, .sampler = sampler, .threads = { n } };

	if (!ask_kernel(gpu, &k)) {
		return false;
	}
	ask_floats(a, what, near, ask_bytes_of(out), 4 * n * each);
	return true;
}

/* -- texels -- */

static bool
put_texels(struct ask_gpu *gpu, struct ask_answer *a)
{
	static const struct { const char *name; uint64_t format; } formats[] = { { "RGBA8", ASK_RGBA8 }, { "BGRA8", ASK_BGRA8 }, { "BGRA8 sRGB", ASK_BGRA8_SRGB },
	    { "RGB10A2", ASK_RGB10A2 }, { "BGR10A2", ASK_BGR10A2 }, { "RGBA16F", ASK_RGBA16F }, { "RG16F", ASK_RG16F }, { "R8", ASK_R8 }, { "RG8", ASK_RG8 },
	    { "R32F", ASK_R32F }, { "RGBA32F", ASK_RGBA32F },
	    { "B5G6R5", ASK_B5G6R5 }, { "BGR5A1", ASK_BGR5A1 }, { "A1BGR5", ASK_A1BGR5 }, { "ABGR4", ASK_ABGR4 } };
	uint32_t at[16 * 9][4];

	for (uint32_t i = 0; i < ASK_COUNT(at); i++) {
		memcpy(at[i], (const uint32_t[4]){ i % 16, i / 16, 0, 0 }, 16);
	}
	for (unsigned f = 0; f < ASK_COUNT(formats); f++) {
		struct NmbTexture *t = textures_filled(gpu, ASK_2D, formats[f].format, 16, 9, 1, 1);

		if (!textures_look(gpu, a, formats[f].name, "ask_texels", t, NULL, at, ASK_COUNT(at), 1e-6f, 1)) {
			return false;
		}
	}
	return true;
}

/* one colour in each block, so that nobody needs a decoder to know what is right */
static bool
put_blocks(struct ask_gpu *gpu, struct ask_answer *a)
{
	/* ASTC: a block that is one colour of 4 x 16 bits. ETC2: both halves 8/15, 4/15, 2/15, and 2/255 more */
	static const uint8_t astc[16] = { 0xfc, 0xfd, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x40, 0x00, 0x80, 0x00, 0xc0, 0xff, 0xff }, etc[8] = { 0x88, 0x44, 0x22, 0 };
	static const float astc_is[4] = { 0.25f, 0.5f, 0.75f, 1 }, etc_is[4] = { 138 / 255.0f, 70 / 255.0f, 36 / 255.0f, 1 };
	static const struct { const char *name; uint64_t format; bool astc; } formats[] = { { "ASTC 4 x 4", ASK_ASTC_4x4, true }, { "ETC2 RGB8", ASK_ETC2_RGB8, false } };
	uint32_t at[64][4];

	for (uint32_t i = 0; i < 64; i++) {
		memcpy(at[i], (const uint32_t[4]){ i % 8, i / 8, 0, 0 }, 16);
	}
	for (unsigned f = 0; f < 2; f++) {
		const struct NmbTextureDescriptor d = ask_describe(ASK_2D, formats[f].format, 8, 8, ASK_READ);
		struct NmbTexture *t = ask_texture(gpu, &d, NULL);
		struct NmbBuffer *out = ask_buffer(gpu, NULL, 64 * 16);
		const uint32_t size = formats[f].astc ? 16 : 8;
		const uint64_t region[6] = { 0, 0, 0, 8, 8, 1 };
		uint8_t blocks[64];
		float should[256];

		for (unsigned i = 0; i < 4; i++) {
			memcpy(blocks + i * size, formats[f].astc ? astc : etc, size);
		}
		for (unsigned i = 0; i < 256; i++) {
			should[i] = (formats[f].astc ? astc_is : etc_is)[i % 4];
		}
		if (t == NULL || !mmd_texture_replace(t, region, 0, 0, blocks, 2 * size, 4 * size, 4 * size) ||
		    !ask_kernel(gpu, &(struct ask_kernel){ .name = "ask_texels", .buffers = { ask_buffer(gpu, at, sizeof(at)), out }, .textures = { t }, .threads = { 64 } })) {
			return false;
		}
		ask_floats_known(a, formats[f].name, -0.002f, ask_bytes_of(out), should, 256);
	}
	return true;
}

static bool
put_missing(struct ask_gpu *gpu, struct ask_answer *a)
{
	static const uint32_t at[][4] = { { 7, 7, 0 }, { 8, 0, 0 }, { 0, 8, 0 }, { 7, 8, 0 }, { 1000000, 0, 0 }, { ~0u, 0, 0 }, { 0, ~0u, 0 }, { 65535, 65535, 0 }, { 3, 3, 1 },
	    { 4, 0, 1 }, { 0, 0, 4 }, { 0, 0, 100 }, { 0, 0, ~0u } };
	static const uint32_t layers[][4] = { { 1, 1, 0, 0 }, { 1, 1, 0, 2 }, { 1, 1, 0, 3 }, { 1, 1, 0, 9 }, { 1, 1, 0, 100000 }, { 8, 1, 0, 0 }, { 1, 1, 1, 0 } };

	return textures_look(gpu, a, "texels, x y z w each", "ask_texels", textures_filled(gpu, ASK_2D, ASK_RGBA32F, 8, 8, 3, 1), NULL, at, ASK_COUNT(at), 0, 1) &&
	    textures_look(gpu, a, "a layer read, and sampled", "ask_layers", textures_filled(gpu, ASK_2D_ARRAY, ASK_RGBA32F, 8, 8, 1, 3), NULL, layers, ASK_COUNT(layers), 0, 2);
}

/* -- filters -- */

/* from the middle of a texel that is 0 to the middle of one that is 1, in 4096 steps: how many there really are */
static bool
put_weights(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { N = 4097 };
	static const uint64_t formats[2] = { ASK_RGBA8, ASK_RGBA16F };
	static float at[N][4];
	const uint32_t bytes[2] = { 0, ~0u };
	uint16_t halves[8] = { 0 };
	float worst = 0;

	for (unsigned i = 0; i < 4; i++) {
		halves[4 + i] = 0x3c00;
	}
	for (uint32_t i = 0; i < N; i++) {
		at[i][0] = 0.25f + 0.5f * (float)i / (N - 1);
		at[i][1] = 0.5f;
	}
	for (unsigned f = 0; f < 2; f++) {
		const struct NmbTextureDescriptor d = ask_describe(ASK_2D, formats[f], 2, 1, ASK_READ);
		struct NmbTexture *t = ask_texture(gpu, &d, f == 0 ? (const void *)bytes : halves);
		struct NmbBuffer *out = ask_buffer(gpu, NULL, 16 * N);
		const struct ask_kernel k = { .name = "ask_samples", .buffers = { ask_buffer(gpu, at, sizeof(at)), out }, .textures = { t }, .sampler = ask_sampler(gpu, ASK_LINEAR, 0),
		    .threads = { N } };
		const float *is = ask_bytes_of(out);
		static float seen[2][N];
		unsigned steps = 1;

		if (!ask_kernel(gpu, &k)) {
			return false;
		}
		for (uint32_t i = 0; i < N; i++) {
			seen[0][i] = is[4 * i];
			seen[1][i] = (float)i / (N - 1);
			steps += i > 0 && is[4 * i] != is[4 * i - 4];
			worst = fmaxf(worst, fabsf(seen[0][i] - seen[1][i]));
		}
		/* 8 bits of a weight are what most GPUs have */
		ask_floats_known(a, f == 0 ? "between 0 and 1 of 8 bits" : "between 0 and 1 of halves", -0.0051f, seen[0], seen[1], N);
		ask_says(a, "%s: %u different values from one texel to the next; the furthest from a straight line is %.5f", f == 0 ? "8 bits" : "halves", steps, (double)worst);
	}
	return true;
}

static unsigned
textures_places(float at[][4], unsigned n)
{
	for (unsigned i = 0; i < n; i++) {
		at[i][0] = (float)(textures_some(i) % 4096) / 1024.0f - 1.5f;
		at[i][1] = (float)(textures_some(i + 1000) % 4096) / 1024.0f - 1.5f;
		at[i][2] = (float)(textures_some(i + 2000) % 100) / 40.0f;
		at[i][3] = 0;
	}
	return n;
}

static bool
put_edges(struct ask_gpu *gpu, struct ask_answer *a)
{
	static const struct { const char *name; uint64_t mode, border; } modes[] = { { "clamp to edge", 0, 0 }, { "mirror clamp", 1, 0 }, { "repeat", 2, 0 },
	    { "mirror repeat", 3, 0 }, { "clamp to zero", 4, 0 }, { "border: nothing", 5, 0 }, { "border: black", 5, 1 }, { "border: white", 5, 2 } };
	struct NmbTexture *t = textures_filled(gpu, ASK_2D, ASK_RGBA8, 16, 16, 1, 1);
	float at[128][4];
	const unsigned n = textures_places(at, 128);

	for (unsigned i = 0; i < 2 * ASK_COUNT(modes); i++) {
		const uint64_t filter = i & 1, mode = modes[i / 2].mode;
		const struct NmbSamplerDescriptor d = { .min_filter = filter, .mag_filter = filter, .s_address = mode, .t_address = mode, .r_address = mode,
		    .border_color = modes[i / 2].border, .normalized = 1, .max_anisotropy = 1, .lod_max = 1000 };
		char what[48];

		snprintf(what, sizeof(what), "%s, %s", modes[i / 2].name, filter != 0 ? "linear" : "nearest");
		if (!textures_look(gpu, a, what, "ask_samples", t, mmd_sampler_new(gpu->device, &d), at, n, -0.012f, 1)) {
			return false;
		}
	}
	return true;
}

static bool
put_levels(struct ask_gpu *gpu, struct ask_answer *a)
{
	struct NmbTexture *t = textures_filled(gpu, ASK_2D, ASK_RGBA8, 64, 32, 7, 1);
	float at[128][4], slopes[48][4];
	const unsigned n = textures_places(at, 128);

	for (unsigned i = 0; i < 48; i++) {
		const float size = powf(2, (float)i / 6 - 1) / 64;

		memcpy(slopes[i], (const float[4]){ size, 0, 0, i % 3 == 0 ? 2 * size : size / 2 }, 16);
	}
	return textures_look(gpu, a, "no levels", "ask_samples", t, ask_sampler(gpu, ASK_LINEAR, ASK_NO_MIPS), at, n, -0.012f, 1) &&
	    textures_look(gpu, a, "the nearest level", "ask_samples", t, ask_sampler(gpu, ASK_LINEAR, ASK_NEAREST_MIP), at, n, -0.012f, 1) &&
	    textures_look(gpu, a, "between levels", "ask_samples", t, ask_sampler(gpu, ASK_LINEAR, ASK_LINEAR_MIP), at, n, -0.02f, 1) &&
	    textures_look(gpu, a, "by a slope", "ask_slanted", t, ask_sampler(gpu, ASK_LINEAR, ASK_LINEAR_MIP), slopes, 48, -0.03f, 1);
}

static bool
put_solids(struct ask_gpu *gpu, struct ask_answer *a)
{
	struct NmbTexture *cube = textures_filled(gpu, ASK_CUBE, ASK_RGBA8, 8, 8, 1, 1), *deep = textures_filled(gpu, ASK_3D, ASK_RGBA8, 8, 8, 1, 8);
	struct NmbSampler *nearest = ask_sampler(gpu, ASK_NEAREST, 0), *linear = ask_sampler(gpu, ASK_LINEAR, 0);
	float inside[96][4], edges[96][4], places[96][4];

	for (unsigned i = 0; i < 96; i++) {
		const unsigned side = i % 6;
		const float s = (float)(textures_some(i) % 100) / 60 - 0.82f, t = (float)(textures_some(i + 7) % 100) / 60 - 0.82f, sign = side & 1 ? -1 : 1;

		for (unsigned k = 0; k < 3; k++) {
			inside[i][k] = k == side / 2 ? sign : k == (side / 2 + 1) % 3 ? s : t;
			/* closer to an edge than to the middle of the last texel */
			edges[i][k] = k == side / 2 ? sign : k == (side / 2 + 1) % 3 ? s : (i & 8 ? -0.97f : 0.97f);
			places[i][k] = (float)(textures_some(3 * i + k) % 1000) / 999;
		}
		inside[i][3] = edges[i][3] = places[i][3] = 0;
	}
	return textures_look(gpu, a, "a cube, nearest", "ask_sides", cube, nearest, inside, 96, -0.012f, 1) &&
	    textures_look(gpu, a, "a cube, linear, inside of a side", "ask_sides", cube, linear, inside, 96, -0.012f, 1) &&
	    textures_look(gpu, a, "a cube, linear, over an edge", "ask_sides", cube, linear, edges, 96, -0.012f, 1) &&
	    textures_look(gpu, a, "3D, nearest", "ask_deep", deep, nearest, places, 96, -0.012f, 1) &&
	    textures_look(gpu, a, "3D, linear", "ask_deep", deep, linear, places, 96, -0.012f, 1);
}

/* a cube's memory seen as six layers, read and written by a side's number */
static bool
put_sides(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { SIDE = 8, N = 6 * SIDE * SIDE };
	const struct NmbTextureDescriptor d = ask_describe(ASK_CUBE, ASK_RGBA8, SIDE, SIDE, ASK_READ | ASK_WRITE);
	struct NmbTexture *filled = textures_filled(gpu, ASK_CUBE, ASK_RGBA8, SIDE, SIDE, 1, 1), *written = ask_texture(gpu, &d, NULL);
	struct NmbBuffer *out = ask_buffer(gpu, NULL, 16 * N);
	uint32_t at[N][4];
	float should[4 * N];

	for (uint32_t i = 0; i < N; i++) {
		const uint32_t x = i % SIDE, y = i / SIDE % SIDE, side = i / SIDE / SIDE;

		memcpy(at[i], (const uint32_t[4]){ x, y, side, 0 }, 16);
		memcpy(should + 4 * i, (const float[4]){ (float)(16 * x) / 255, (float)(16 * y) / 255, (float)(16 * side) / 255, 1 }, 16);
	}
	if (!textures_look(gpu, a, "read", "ask_side_texels", filled, NULL, at, N, 1e-6f, 1) ||
	    !ask_kernel(gpu, &(struct ask_kernel){ .name = "ask_sides_written", .textures = { written }, .threads = { SIDE, SIDE, 6 }, .group = { SIDE, SIDE } }) ||
	    !ask_kernel(gpu, &(struct ask_kernel){ .name = "ask_side_texels", .buffers = { ask_buffer(gpu, at, sizeof(at)), out }, .textures = { written }, .threads = { N } })) {
		return false;
	}
	ask_floats_known(a, "written, and read", 1e-6f, ask_bytes_of(out), should, 4 * N);
	return true;
}

static bool
put_shadows(struct ask_gpu *gpu, struct ask_answer *a)
{
	struct NmbTexture *t = textures_filled(gpu, ASK_2D, ASK_DEPTH32F, 16, 16, 1, 1);
	float at[64][4];

	for (unsigned i = 0; i < 64; i++) {
		memcpy(at[i], (const float[4]){ (float)(textures_some(i) % 100) / 99, (float)(textures_some(i + 9) % 100) / 99, (float)(i % 9) / 8, 0 }, 16);
	}
	for (uint64_t filter = 0; filter < 2; filter++) {
		for (uint64_t compare = 1; compare < 8; compare += 2) {
			const struct NmbSamplerDescriptor d = { .min_filter = filter, .mag_filter = filter, .normalized = 1, .max_anisotropy = 1, .compare = compare, .lod_max = 1000 };
			char what[48];

			snprintf(what, sizeof(what), "comparison %u, %s", (unsigned)compare, filter != 0 ? "linear" : "nearest");
			if (!textures_look(gpu, a, what, "ask_shadows", t, mmd_sampler_new(gpu->device, &d), at, 64, -0.012f, 1)) {
				return false;
			}
		}
	}
	return true;
}

static bool
put_four(struct ask_gpu *gpu, struct ask_answer *a)
{
	struct NmbTexture *t = textures_filled(gpu, ASK_2D, ASK_RGBA8, 16, 16, 1, 1);
	float at[64][4];

	/* not where a place is on the line between two texels */
	for (unsigned i = 0; i < 64; i++) {
		memcpy(at[i], (const float[4]){ ((float)(textures_some(i) % 16) + 0.3f) / 16, ((float)(textures_some(i + 9) % 16) + 0.7f) / 16, 0, 0 }, 16);
	}
	return textures_look(gpu, a, "gathered: green of four", "ask_gathers", t, ask_sampler(gpu, ASK_LINEAR, 0), at, 64, -0.001f, 1) &&
	    textures_look(gpu, a, "bicubic, out of nine linear ones", "ask_cubic", t, NULL, at, 64, -0.03f, 1);
}

/* -- which one -- */

static bool
put_chosen(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { N = 256 };
	struct ask_kernel k = { .name = "ask_chosen", .sampler = ask_sampler(gpu, ASK_NEAREST, 0), .threads = { N } };
	const struct NmbTextureDescriptor d = ask_describe(ASK_2D, ASK_RGBA8, 1, 1, ASK_READ);
	struct NmbBuffer *out = ask_buffer(gpu, NULL, 16 * N);
	uint32_t which[N];
	float should[4 * N];

	for (uint32_t i = 0; i < 4; i++) {
		const uint32_t color = 0xff000000u | 60 * (i + 1);

		k.textures[i] = ask_texture(gpu, &d, &color);
	}
	for (uint32_t i = 0; i < N; i++) {
		which[i] = i < 64 ? 2 : textures_some(i);
		memcpy(should + 4 * i, (const float[4]){ (float)(60 * ((which[i] & 3) + 1)) / 255.0f, 0, 0, 1 }, 16);
	}
	k.buffers[0] = ask_buffer(gpu, which, sizeof(which));
	k.buffers[1] = out;
	if (!ask_kernel(gpu, &k)) {
		return false;
	}
	ask_floats_known(a, "64 with the same one, then each its own", -0.001f, ask_bytes_of(out), should, 4 * N);
	return true;
}

/* -- written, and seen -- */

static bool
put_written(struct ask_gpu *gpu, struct ask_answer *a)
{
	static const struct { const char *name; uint64_t format; } formats[] = { { "RGBA8", ASK_RGBA8 }, { "BGRA8", ASK_BGRA8 }, { "RGB10A2", ASK_RGB10A2 },
	    { "RGBA16F", ASK_RGBA16F }, { "R8", ASK_R8 }, { "RG8", ASK_RG8 }, { "R32F", ASK_R32F }, { "RGBA32F", ASK_RGBA32F } };

	for (unsigned f = 0; f < ASK_COUNT(formats); f++) {
		const struct NmbTextureDescriptor d = ask_describe(ASK_2D, formats[f].format, 64, 32, ASK_READ | ASK_WRITE);
		struct NmbTexture *t = ask_texture(gpu, &d, NULL);

		if (!ask_kernel(gpu, &(struct ask_kernel){ .name = "ask_written", .textures = { t }, .threads = { 64, 32 }, .group = { 8, 8 } })) {
			return false;
		}
		ask_shown(a, formats[f].name, t);
	}
	return true;
}

/* a texture's texels put anew each time, and read by the GPU: an old one is in a cache of its texture unit */
static bool
put_renewed(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { N = 32 };
	const uint32_t rounds = gpu->model ? 3 : 100, none = 0;
	const struct NmbTextureDescriptor d = ask_describe(ASK_2D, ASK_RGBA8, N, N, ASK_READ);
	const uint64_t region[6] = { 0, 0, 0, N, N, 1 };
	struct NmbTexture *t = ask_texture(gpu, &d, NULL);
	static uint32_t at[N * N][4], texels[N * N];
	struct NmbBuffer *places, *out = ask_buffer(gpu, NULL, sizeof(at));
	uint32_t old = 0;

	for (uint32_t i = 0; i < N * N; i++) {
		at[i][0] = i % N;
		at[i][1] = i / N;
	}
	places = ask_buffer(gpu, at, sizeof(at));
	for (uint32_t r = 0; r < rounds; r++) {
		const float *is = ask_bytes_of(out);

		for (uint32_t i = 0; i < N * N; i++) {
			texels[i] = (r * 37 + i) & 255;
		}
		if (!mmd_texture_replace(t, region, 0, 0, texels, 4 * N, 4 * N * N, 4 * N * N) ||
		    !ask_kernel(gpu, &(struct ask_kernel){ .name = "ask_texels", .buffers = { places, out }, .textures = { t }, .threads = { N * N } })) {
			return false;
		}
		for (uint32_t i = 0; i < N * N; i++) {
			old += (uint32_t)lrintf(is[4 * i] * 255) != texels[i];
		}
	}
	ask_words_known(a, "texels that were not the new ones", &old, &none, 1);
	return true;
}

static const struct ask_question textures_questions[] = {
	{ "texels", "every texel of a texture, by its number, in the formats the interface uses",
	    "all wrong: the order of texels in memory or the image's state (state/pvr_layout.c, pvr_image.c). One format: its row in driver/format/pvr_formats.c", put_texels, 0 },
	{ "renewed", "texels that the CPU replaces before each of 100 kernels", "old texels: the texture unit's cache is not emptied between jobs", put_renewed, 0 },
	{ "weights", "how fine the steps between two texels are", "half as many steps are no fault; a jump at one end is the half texel's place", put_weights, 0 },
	{ "edges", "each way to go on behind a texture's edge, nearest and linear", "the sampler's word for that way (state/pvr_sampler.c)", put_edges, 0 },
	{ "levels", "levels chosen by number and by slope", "the sampler's least and most level (state/pvr_sampler.c); by a slope a little off is a rounder ellipse", put_levels, 0 },
	{ "solids", "cubes inside a side and over an edge, and 3D", "only over an edge: the chip filters there as Apple's does not, or needs a bit for it", put_solids, 0 },
	{ "sides", "a cube's texels read and written by the side's number", "the sides are not one behind the other as layers are (driver/objects, the cube's second image)", put_sides, 0 },
	{ "shadows", "depths compared by the sampler", "the comparison's number, or which side of it the reference is on", put_shadows, 0 },
	{ "four", "four texels at once, and a bicubic filter made of linear ones", "the order of the four; bicubic a little off: the steps of `weights`", put_four, 0 },
	{ "missing", "texels, levels and layers there are not",
	    "Metal wants 0 for a read, and the last layer for a sample. Other colours: the compiler has to look first (compiler/nir/pvr_nir_lower_texture.c)", put_missing, 0 },
	{ "chosen", "a texture that each thread chooses", "right for the first 64 only: a task has one handle, and the loop over them is wrong (pvr_nir_lower_chosen.c)", put_chosen, 0 },
	{ "written", "textures written by a kernel, in eight formats", "one format: how a pixel is packed (state/pvr_pixel.c)", put_written, 0 },
	{ "blocks", "ASTC and ETC2, blocks of one colour", "the format's number (driver/format/pvr_formats.c), or the size of a block in the image's state", put_blocks, ASK_NO_MODEL },
};

const struct ask_questions ask_about_textures = { textures_questions, ASK_COUNT(textures_questions) };
