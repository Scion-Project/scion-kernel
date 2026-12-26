/* SPDX-License-Identifier: MIT-0 */
/* Kernels in AIR, the form Apple's Metal compiler writes, all the way: mali-metal/shaders/<name>.ll or the
 * one next to this says what each does. */
#include "pvr_nir_test_textures.h"

#include "nir_air.h"

#define KERNEL_SIZE     40u             /* of a group */
#define KERNEL_GROUPS   5u
#define KERNEL_ADDS     1234u

static size_t
kernel_read(const char *file, void *to, size_t room)
{
	FILE *f = fopen(file, "rb");
	size_t n = f != NULL ? fread(to, 1, room, f) : 0;

	if (f != NULL) {
		fclose(f);
	}
	return n;
}

static struct run run;

/* mm_tg_cs: threadgroup memory of its own and of the dispatch's, a barrier */
static void
kernel_group(nir_builder *b)
{
	const uint32_t *out = (const uint32_t *)run.buffer[0], *info = (const uint32_t *)run.buffer[2];

	run.groups[0] = KERNEL_GROUPS;
	run.local[0] = KERNEL_SIZE;
	run.more_bytes = 128 * KERNEL_SIZE;
	((uint32_t *)run.buffer[1])[0] = KERNEL_ADDS;
	if (!test_run(b, &run)) {
		return;
	}
	for (unsigned i = 0; i < KERNEL_SIZE * KERNEL_GROUPS; i++) {
		uint32_t next = (i % KERNEL_SIZE + 1) % KERNEL_SIZE;

		test_check(out[2 * i] == next + KERNEL_ADDS, "kernel: its own array", out[2 * i], next + KERNEL_ADDS);
		test_check(out[2 * i + 1] == next + 2000, "kernel: the argument", out[2 * i + 1], next + 2000);
	}
	test_check(info[0] == KERNEL_GROUPS, "kernel: groups", info[0], KERNEL_GROUPS);
	test_check(info[1] == KERNEL_SIZE, "kernel: size", info[1], KERNEL_SIZE);
}

/* mm_scratch_cs: an array of its own */
static void
kernel_scratch(nir_builder *b)
{
	const uint32_t *out = (const uint32_t *)run.buffer[0];

	run.groups[0] = 2;
	run.local[0] = KERNEL_SIZE;
	((uint32_t *)run.buffer[1])[0] = KERNEL_ADDS;
	if (!test_run(b, &run)) {
		return;
	}
	for (unsigned i = 0; i < 2 * KERNEL_SIZE; i++) {
		test_check(out[i] == (i & 15) * KERNEL_ADDS, "kernel: an array", out[i], (i & 15) * KERNEL_ADDS);
	}
}

/* mm_ballot_cs: who of a SIMD-group has a number that can be divided by three; the odd ones store the upper half */
static void
kernel_ballot(nir_builder *b)
{
	const uint32_t *out = (const uint32_t *)run.buffer[0];

	run.groups[0] = 3;
	run.local[0] = 64;
	if (!test_run(b, &run)) {
		return;
	}
	for (unsigned i = 0; i < 3 * 64; i++) {
		uint32_t want = 0;

		for (unsigned lane = 0; lane < 32 && i % 2 == 0; lane++) {
			want |= (uint32_t)((i / 32 * 32 + lane) % 3 == 0) << lane;
		}
		test_check(out[i] == want, "kernel: a ballot", out[i], want);
	}
}

#define SIMD_SIZE       64u

/* what thread `at` of a group gives to pvr_simd_cs's functions, and with `filling` the other one */
static uint32_t
simd_given(unsigned at, bool filling)
{
	uint32_t v = at * 0x01010101u + 7u;

	return filling ? ~v : v;
}

/* pvr_simd_cs: shifts with filling, rotations, and what a quad does, by the tables of Metal's specification */
static void
kernel_simd(nir_builder *b)
{
	const uint32_t *out = (const uint32_t *)run.buffer[0];

	run.groups[0] = 2;
	run.local[0] = SIMD_SIZE;
	if (!test_run(b, &run)) {
		return;
	}
	for (unsigned i = 0; i < 2 * SIMD_SIZE; i++) {
		unsigned lane = i % 32, group = i - lane, eight = i - i % 8, quad = i - i % 4;
		uint32_t product = 1, every = 0, before = 0, sum = 0, want[16];

		for (unsigned k = 0; k < 32; k++) {
			product *= 2 * k + 1;
			every ^= simd_given(group + k, false);
			before += k <= lane ? simd_given(group + k, false) : 0;
			sum += k < 4 ? simd_given(quad + k, false) : 0;
		}
		want[0] = i % 8 < 6 ? simd_given(i + 2, false) : simd_given(eight + i % 8 - 6, true);
		want[1] = i % 8 >= 2 ? simd_given(i - 2, false) : simd_given(eight + i % 8 + 6, true);
		want[2] = lane < 27 ? simd_given(i + 5, false) : simd_given(group + lane - 27, true);
		want[3] = simd_given(group + (lane + 3) % 32, false);
		want[4] = simd_given(group + (lane + 29) % 32, false);
		want[5] = simd_given(quad + (i + 3) % 4, false);
		want[6] = i % 4 >= 1 ? simd_given(i - 1, false) : simd_given(quad + 3, true);
		want[7] = product;
		want[8] = every;
		want[9] = before;
		want[10] = sum;
		want[11] = simd_given(quad + 3, false);
		want[12] = simd_given(quad, false);
		want[13] = i % 4 == 0;
		want[14] = quad % 3 != 0 && (quad + 1) % 3 != 0 && (quad + 2) % 3 != 0 && (quad + 3) % 3 != 0;
		want[15] = quad % 7 == 0 || quad % 7 > 3;
		for (unsigned k = 0; k < 16; k++) {
			test_check(out[16 * i + k] == want[k], "kernel: simd", out[16 * i + k], want[k]);
		}
	}
}

/* -- textures -- */

#define IMAGE_WIDTH     32u
#define IMAGE_HEIGHT    16u

/* a grid as large as image 0 is, in groups of 8 x 4, or of 8 in one row */
static void
kernel_grid(enum glsl_sampler_dim dim, enum pvr_pixel pixel)
{
	bool flat = dim == GLSL_SAMPLER_DIM_2D;

	run.groups[0] = IMAGE_WIDTH / 8u;
	run.groups[1] = flat ? IMAGE_HEIGHT / 4u : 1;
	run.local[0] = 8;
	run.local[1] = flat ? 4 : 1;
	test_image(&run, 0, dim, false, pixel, 1);
	run.sampler[0] = test_sampler(true);
	for (unsigned i = 0; i < sizeof(run.texels[0]); i += 4) {
		*(uint32_t *)(run.texels[0] + i) = fui((float)(test_random() % 1000u));
	}
}

/* the middle of every texel is the texel itself */
static void
kernel_sampled(nir_builder *b, enum glsl_sampler_dim dim)
{
	kernel_grid(dim, PVR_PIXEL_RGBA32_FLOAT);
	if (!test_run(b, &run)) {
		return;
	}
	for (unsigned i = 0; i < 4u * 8u * run.groups[0] * run.local[1] * run.groups[1]; i++) {
		uint32_t got = ((const uint32_t *)run.buffer[0])[i], want;

		memcpy(&want, test_texel(&run, 0, 0, i / 4 % IMAGE_WIDTH, i / 4 / IMAGE_WIDTH, 0, 0) + 4u * (i % 4), 4);
		test_check(got == want, "kernel: a texture sampled", got, want);
	}
}

/* mm_sample_cs and mm_sample1d_cs: a texture copied into a buffer by sampling it */
static void
kernel_sample(nir_builder *b)
{
	kernel_sampled(b, GLSL_SAMPLER_DIM_2D);
}

static void
kernel_sample_row(nir_builder *b)
{
	kernel_sampled(b, GLSL_SAMPLER_DIM_1D);
}

/* mm_texw_cs: every texel gets a number of its own, and where it is */
static void
kernel_write(nir_builder *b)
{
	kernel_grid(GLSL_SAMPLER_DIM_2D, PVR_PIXEL_RGBA32_UINT);
	((uint32_t *)run.buffer[0])[0] = KERNEL_ADDS;
	if (!test_run(b, &run)) {
		return;
	}
	for (uint32_t i = 0; i < IMAGE_WIDTH * IMAGE_HEIGHT; i++) {
		const uint32_t *got = (const uint32_t *)test_texel(&run, 0, 0, i % IMAGE_WIDTH, i / IMAGE_WIDTH, 0, 0);
		const uint32_t want[4] = { i * 0x9e3779b1u + KERNEL_ADDS, i % IMAGE_WIDTH, i / IMAGE_WIDTH, 0xdead };

		for (unsigned k = 0; k < 4; k++) {
			test_check(got[k] == want[k], "kernel: a texel written", got[k], want[k]);
		}
	}
}

/* mm_texsz_cs: how large the image is, into its texels */
static void
kernel_size(nir_builder *b)
{
	const uint32_t want[4] = { IMAGE_WIDTH, IMAGE_HEIGHT, IMAGE_WIDTH / 2u, 48879 };

	kernel_grid(GLSL_SAMPLER_DIM_2D, PVR_PIXEL_RGBA32_UINT);
	if (!test_run(b, &run)) {
		return;
	}
	for (uint32_t i = 0; i < 4u * IMAGE_WIDTH * IMAGE_HEIGHT; i++) {
		uint32_t got = ((const uint32_t *)test_texel(&run, 0, 0, i / 4 % IMAGE_WIDTH, i / 4 / IMAGE_WIDTH, 0, 0))[i % 4];

		test_check(got == want[i % 4], "kernel: a size", got, want[i % 4]);
	}
}

void
test_kernel(const char *file)
{
	static const struct { const char *name; void (*test)(nir_builder *b); } kernels[] = {
		{ "mm_tg_cs", kernel_group }, { "mm_scratch_cs", kernel_scratch }, { "mm_ballot_cs", kernel_ballot }, { "pvr_simd_cs", kernel_simd },
		{ "mm_sample_cs", kernel_sample }, { "mm_sample1d_cs", kernel_sample_row }, { "mm_texw_cs", kernel_write },
		{ "mm_texsz_cs", kernel_size },
	};
	static uint8_t code[65536];
	const struct air_to_nir_options options = { .fold_through_scratch = true, .image_levels = true };
	struct air_shader_info about;
	const char *error = "cannot be read";
	void *all = ralloc_context(NULL);
	size_t size = kernel_read(file, code, sizeof(code));
	nir_builder b = { .fp_math_ctrl = nir_fp_no_fast_math, .shader = size != 0 ? air_to_nir(all, code, size, NULL, &options, &pvr_nir_options, &about, &error) : NULL };

	test_check(b.shader != NULL, file, 0, 1);
	if (b.shader == NULL) {
		fprintf(stderr, "%s: %s\n", file, error);
		ralloc_free(all);
		return;
	}
	memset(&run, 0, sizeof(run));
	run.groups[0] = run.groups[1] = run.groups[2] = run.local[1] = run.local[2] = 1;
	for (unsigned i = 0; i < ARRAY_SIZE(kernels); i++) {
		if (strstr(file, kernels[i].name) != NULL) {
			kernels[i].test(&b);
			ralloc_free(all);
			return;
		}
	}
	test_check(test_more(file, &b) || test_sets(file, &b) || test_calls(file, &b) || test_sides(file, &b) || test_air_draw(file, &b), "a kernel nobody has a test for", 0, 1);
	ralloc_free(all);
}
