/* SPDX-License-Identifier: MIT-0 */
/* Kernels in AIR that have their textures from an argument buffer, or choose one while they run: those tests/air/sets.py writes. */
#include "pvr_nir_test_textures.h"

#define THREADS 256u            /* 32 x 8 of an image's texels */

static struct run run;

/* `n` images 32 texels wide, the last one 16, of numbers nobody would guess */
static void
sets_images(unsigned n)
{
	for (unsigned i = 0; i < n; i++) {
		test_image(&run, i, GLSL_SAMPLER_DIM_2D, false, PVR_PIXEL_RGBA32_FLOAT, 1);
		for (unsigned k = 0; k < sizeof(run.texels[i]) / 4u; k++) {
			((float *)run.texels[i])[k] = (float)(test_random() % 10000u);
		}
	}
	run.image[n - 1u].width = 16;
	run.groups[0] = 4;
	run.local[0] = THREADS / 4u;
}

/* the red of a texel, 0 beside of the image */
static float
sets_texel(unsigned n, uint32_t x, uint32_t y)
{
	float is = 0.0f;

	if (x < run.image[n].width) {
		memcpy(&is, test_texel(&run, n, 0, x, y, 0, 0), sizeof(is));
	}
	return is;
}

static void
sets_same(float got, float want, const char *what)
{
	test_check(fabsf(got - want) < 0.02f, what, fui(got), fui(want));
}

/* pvr_sets_cs: textures and samplers have their places in the order the shader first loads them, and the set is buffer 1 */
static void
sets_members(nir_builder *b)
{
	enum { RESULTS = 6 };
	const float *out = (const float *)run.buffer[0];
	uint32_t *number = (uint32_t *)run.buffer[2];
	const float add = 5.5f, scale = 0.25f;
	const uint32_t step = 77;

	sets_images(3);
	memset(run.buffer[1], 0xee, 64);
	memcpy(run.buffer[1] + 8, &add, 4);
	memcpy(run.buffer[1] + 48, &scale, 4);
	memcpy(run.buffer[1] + 56, &step, 4);
	run.sampler[0] = test_sampler(false);
	for (unsigned i = 0; i < THREADS; i++) {
		number[i] = test_random() % 8u;
	}
	if (!test_run(b, &run)) {
		return;
	}
	for (uint32_t i = 0; i < THREADS; i++) {
		const float *got = out + RESULTS * i;
		uint32_t x = i % 32u, y = i / 32u, n = number[i];

		sets_same(got[0], sets_texel(n & 1u, x, y), "one of two textures in a row in a set");
		sets_same(got[1], n & 2u ? sets_texel(2, x / 2u, y) : sets_texel(1, x, y), "one of two textures by a select");
		sets_same(got[2], sets_texel(n & 4u ? 2 : 0, x, y), "the texture of the branch taken");
		sets_same(got[3], n & 4u ? 16.0f : 32.0f, "how wide the texture of the branch taken is");
		sets_same(got[4], (float)i * scale + add, "two numbers of a set");
		sets_same(got[5], (float)step, "a number behind the struct in a set");
	}
}

/* pvr_arrays_cs: each a quarter of a texel beside the middle, which only a linear sampler sees */
static void
sets_arrays(nir_builder *b)
{
	const float *out = (const float *)run.buffer[0];
	uint32_t *number = (uint32_t *)run.buffer[1];

	sets_images(4);
	run.sampler[1] = test_sampler(true);
	run.sampler[2] = test_sampler(false);
	for (unsigned i = 0; i < THREADS; i++) {
		number[i] = test_random() % 3u | (test_random() % 2u) << 2;
	}
	if (!test_run(b, &run)) {
		return;
	}
	for (uint32_t i = 0; i < THREADS; i++) {
		uint32_t x = i % 32u, y = i / 32u, texture = number[i] % 4u + 1u;

		/* the last one is half as wide, and its texel's middle a quarter of one from here, to the other side for the odd ones */
		if (texture != 3u) {
			float is = sets_texel(texture, x, y), next = sets_texel(texture, MIN2(x + 1u, 31u), y);

			sets_same(out[2u * i], number[i] < 4u ? is * 0.75f + next * 0.25f : is, "a texture and a sampler by their numbers");
		} else if (number[i] >= 4u) {
			sets_same(out[2u * i], sets_texel(3, x / 2u, y), "a narrower texture by its number");
		}
		sets_same(out[2u * i + 1u], sets_texel(3, x / 2u, y), "the last ones of arrays given by value");
	}
}

bool
test_sets(const char *file, nir_builder *b)
{
	memset(&run, 0, sizeof(run));
	run.groups[0] = run.groups[1] = run.groups[2] = run.local[1] = run.local[2] = 1;
	if (strstr(file, "sets_cs") != NULL) {
		sets_members(b);
	} else if (strstr(file, "pvr_arrays_cs") != NULL) {
		sets_arrays(b);
	} else {
		return false;
	}
	return true;
}
