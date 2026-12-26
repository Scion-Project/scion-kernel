/* SPDX-License-Identifier: MIT-0 */
/* The kernel tests/air/sides.py writes: texels of cubes and of arrays of cubes, read and written by x, y, side, cube and level. */
#include "pvr_nir_test_textures.h"

#include <string.h>

#define THREADS 256u
#define WORDS   5u
#define SIDE    8u              /* texels, of a cube's largest level */
#define SIDES   6u
#define LEVELS  3u              /* those that are looked at: there is one more in front, which no view of ours has */
#define CUBES   3u
#define UNTOUCHED 0xa5a5a5a5u

static struct run run;

/* the texel thread `i` means, of image n */
static uint32_t *
sides_texel(unsigned n, const uint32_t *in)
{
	const uint32_t cube = run.image[n].array ? in[3] : 0;

	return (uint32_t *)test_texel(&run, n, 1 + in[4], in[0], in[1], 0, cube * SIDES + in[2]);
}

static void
sides_images(void)
{
	for (unsigned n = 0; n < 4; n++) {
		test_image(&run, n, GLSL_SAMPLER_DIM_CUBE, n % 2 != 0, PVR_PIXEL_R32_FLOAT, LEVELS + 1);
		run.image[n].width = run.image[n].height = 2 * SIDE;
		run.image[n].first_level = 1;
		run.image[n].level_count = LEVELS;
		for (unsigned i = 0; i < RUN_TEXELS / 4; i++) {
			((uint32_t *)run.texels[n])[i] = n < 2 ? fui((float)(test_random() % 2000u)) : UNTOUCHED;
		}
	}
}

bool
test_sides(const char *file, nir_builder *b)
{
	uint32_t *in = (uint32_t *)run.buffer[1];
	const uint32_t *got = (const uint32_t *)run.buffer[0];

	if (strstr(file, "pvr_sides_cs") == NULL) {
		return false;
	}
	memset(&run, 0, sizeof(run));
	run.groups[0] = 4;
	run.groups[1] = run.groups[2] = run.local[1] = run.local[2] = 1;
	run.local[0] = THREADS / 4u;
	sides_images();
	for (unsigned i = 0; i < THREADS; i++, in += WORDS) {
		in[4] = i % LEVELS;
		in[0] = test_random() % (SIDE >> in[4]);
		in[1] = test_random() % (SIDE >> in[4]);
		in[2] = test_random() % SIDES;
		in[3] = test_random() % CUBES;
	}
	if (!test_run(b, &run)) {
		return true;
	}
	in = (uint32_t *)run.buffer[1];
	for (unsigned i = 0; i < THREADS; i++, in += WORDS) {
		const uint32_t one = *sides_texel(0, in), many = *sides_texel(1, in);

		test_check(got[3 * i] == one, "a texel of a cube", got[3 * i], one);
		test_check(got[3 * i + 1] == one, "a texel of a cube, with a read sampler", got[3 * i + 1], one);
		test_check(got[3 * i + 2] == many, "a texel of an array of cubes", got[3 * i + 2], many);
		test_check(*sides_texel(2, in) == one, "a texel written to a cube", *sides_texel(2, in), one);
		test_check(*sides_texel(3, in) == many, "a texel written to an array of cubes", *sides_texel(3, in), many);
	}
	/* and nothing else was: what is left over once those are as they were */
	in = (uint32_t *)run.buffer[1];
	for (unsigned i = 0; i < THREADS; i++, in += WORDS) {
		*sides_texel(2, in) = *sides_texel(3, in) = UNTOUCHED;
	}
	for (unsigned i = 0; i < RUN_TEXELS / 2; i++) {
		const uint32_t word = ((const uint32_t *)run.texels[2 + i / (RUN_TEXELS / 4)])[i % (RUN_TEXELS / 4)];

		if (word != UNTOUCHED) {
			test_check(false, "a texel of a cube nobody meant", i, word);
			break;
		}
	}
	return true;
}
