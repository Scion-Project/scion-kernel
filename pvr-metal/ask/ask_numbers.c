/* SPDX-License-Identifier: MIT-0 */
/* Does it run a shader, and are its numbers the model's? Everything else is built on these. */
#include "ask_work.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* what comes out of one kernel that has a buffer to read and one to write */
static uint32_t *
numbers_of(struct ask_gpu *gpu, const char *name, const void *in, size_t in_n, uint32_t threads, uint32_t words)
{
	struct NmbBuffer *out = ask_buffer(gpu, NULL, 4ull * words * threads);
	const struct ask_kernel k = { .name = name, .buffers = { ask_buffer(gpu, in, in_n), out }, .threads = { threads } };

	return ask_kernel(gpu, &k) ? ask_bytes_of(out) : NULL;
}

/* a kernel gives each thread's results next to each other; a row here has one of them for every thread */
static void
numbers_rows(struct ask_answer *a, const uint32_t *all, uint32_t threads, const char *const *names, uint32_t n, float near, bool floats)
{
	uint32_t row[256];

	for (uint32_t i = 0; i < n; i++) {
		for (uint32_t t = 0; t < threads; t++) {
			row[t] = all[t * n + i];
		}
		if (floats) {
			ask_floats(a, names[i], near, (const float *)row, threads);
		} else {
			ask_words(a, names[i], row, threads);
		}
	}
}

/* -- */

static bool
put_store(struct ask_gpu *gpu, struct ask_answer *a)
{
	enum { N = 1024 };
	uint32_t in[N], should[N];
	const uint32_t *out;

	for (uint32_t i = 0; i < N; i++) {
		in[i] = i * 77777u + 5;
		should[i] = (in[i] * 0x01000193u) ^ i;
	}
	out = numbers_of(gpu, "ask_store", in, sizeof(in), N, 1);
	if (out != NULL) {
		ask_words_known(a, "stored", out, should, N);
	}
	return out != NULL;
}

/* a grid of `all` threads in groups of 4 x 3 x 2; those at its ends are smaller when `all` does not divide */
static bool
numbers_grid(struct ask_gpu *gpu, struct ask_answer *a, const char *name, const uint32_t all[3])
{
	enum { W = 10, MOST = 512 };
	static const uint32_t whole[3] = { 4, 3, 2 };
	const uint32_t n = all[0] * all[1] * all[2];
	struct NmbBuffer *out = ask_buffer(gpu, NULL, 4 * W * MOST);
	const struct ask_kernel k = { .name = "ask_where", .buffers = { out }, .threads = { all[0], all[1], all[2] }, .group = { whole[0], whole[1], whole[2] } };
	uint32_t should[W * MOST];

	for (uint32_t i = 0; i < n; i++) {
		const uint32_t at[3] = { i % all[0], i / all[0] % all[1], i / all[0] / all[1] };
		uint32_t *s = should + W * i, index = 0, size[3], groups[3];

		for (int side = 2; side >= 0; side--) {
			const uint32_t left = all[side] - at[side] / whole[side] * whole[side];

			groups[side] = (all[side] + whole[side] - 1) / whole[side];
			size[side] = left < whole[side] ? left : whole[side];
			s[side] = at[side] / whole[side];
			s[3 + side] = at[side] % whole[side];
			index = index * size[side] + s[3 + side];
		}
		s[6] = index;
		s[7] = all[0] << 16 | all[1] << 8 | all[2];
		s[8] = size[0] << 16 | size[1] << 8 | size[2];
		s[9] = groups[0] << 16 | groups[1] << 8 | groups[2];
	}
	if (!ask_kernel(gpu, &k)) {
		return false;
	}
	ask_words_known(a, name, ask_bytes_of(out), should, W * n);
	return true;
}

static bool
put_where(struct ask_gpu *gpu, struct ask_answer *a)
{
	return numbers_grid(gpu, a, "in whole groups", (const uint32_t[]){ 12, 6, 6 }) && numbers_grid(gpu, a, "in groups that are smaller at the end", (const uint32_t[]){ 10, 7, 3 }) &&
	    numbers_grid(gpu, a, "in one group that is smaller", (const uint32_t[]){ 3, 2, 1 });
}

/* -- floats -- */

static const float numbers_pairs[][2] = {
	{ 0, 1 }, { -0.0f, 0 }, { 1, 3 }, { -1, 3 }, { 0.5f, -0.5f }, { 1.5f, 2 }, { 2.5f, 2 }, { -2.5f, 1 }, { 1e10f, 1e-10f }, { 1e30f, 1e30f }, { 1e-30f, 1e-20f },
	{ 1e-39f, 1 }, { 3.14159265f, 2.71828183f }, { 100.25f, 0.3f }, { 0.1f, 0.2f }, { 16777217.0f, 1 }, { 0.99999994f, 1 }, { INFINITY, 1 }, { -INFINITY, INFINITY },
	{ NAN, 1 }, { 1, NAN }, { INFINITY, INFINITY }, { 255, 256 }, { 0.00392156886f, 255 }, { 65504, 1.0009765625f }, { 65520, 0.5f }, { 2049, 0.333333f },
	{ 5.9604645e-8f, 0.5f }, { 6.1035156e-5f, 0.25f }, { 1.00048828125f, 1.0f }, { -7.75f, 0.125f }, { 1234.567f, -9.875f },
	/* a x b + a says whether the product was rounded before the sum */
	{ 1.000244140625f, -1.000244140625f },
};
#define NUMBERS_PAIRS   ASK_COUNT(numbers_pairs)

static bool
put_exact(struct ask_gpu *gpu, struct ask_answer *a)
{
	static const char *const names[12] = { "a + b", "a - b", "a * b", "fma(a, b, a)", "min", "max", "saturate", "floor", "ceil", "rint", "|a| < b", "a == b" };
	const uint32_t *out = numbers_of(gpu, "ask_exact", numbers_pairs, sizeof(numbers_pairs), NUMBERS_PAIRS, 12);

	if (out != NULL) {
		/* a unit in the last place: whether it rounds or cuts is told below */
		numbers_rows(a, out, NUMBERS_PAIRS, names, 12, 0, true);
	}
	return out != NULL;
}

/* only places where the functions have a value: a > 0 */
static bool
put_close(struct ask_gpu *gpu, struct ask_answer *a)
{
	static const char *const names[12] = { "a / b", "1 / a", "sqrt", "1 / sqrt", "exp2(b)", "log2", "pow(a, b)", "sin(b)", "cos(b)", "atan2(b, a)", "tanh(b)", "exp(b)" };
	float in[64][2];
	const uint32_t *out;

	for (unsigned i = 0; i < 64; i++) {
		in[i][0] = powf(1.7f, (float)i - 30) + 0.013f * (float)i;
		in[i][1] = ((float)i - 31.5f) * 0.31f;
	}
	out = numbers_of(gpu, "ask_close", in, sizeof(in), 64, 12);
	if (out != NULL) {
		/* Metal allows a few units in the last place, and as much as 2^-7 far from 0 in "fast" sines */
		numbers_rows(a, out, 64, names, 12, 2e-5f, true);
	}
	return out != NULL;
}

static bool
put_halves(struct ask_gpu *gpu, struct ask_answer *a)
{
	static const char *const names[12] = { "half(a)", "a + b", "a * b", "fma(a, b, a)", "min", "max", "saturate", "a < b", "float(half(a))", "floor", "a - b", "abs" };
	const uint32_t *out = numbers_of(gpu, "ask_halves", numbers_pairs, sizeof(numbers_pairs), NUMBERS_PAIRS, 12);

	if (out != NULL) {
		numbers_rows(a, out, NUMBERS_PAIRS, names, 12, 0, false);
	}
	return out != NULL;
}

static bool
put_converted(struct ask_gpu *gpu, struct ask_answer *a)
{
	static const char *const names[12] = { "int(a)", "uint(a)", "short(a)", "ushort(a)", "char(a)", "uchar(a)", "float(its bits as uint)", "float(its bits as int)",
	    "to unorm4x8", "to snorm2x16", "from unorm4x8", "halves to unorm2x16" };
	static const float in[] = { 0, 1, -1, 0.5f, 1.5f, 2.5f, -1.5f, 127.5f, 128, -128.5f, 255.4f, 256, 300, -300, 32768, 65535.5f, 65536, -40000, 1e9f, 3e9f, 5e9f, -3e9f,
	    1e20f, -1e20f, INFINITY, -INFINITY, NAN, 0.5019608f, 0.49803922f, 0.0019607843f, 0.99999994f, 1e-10f };
	const uint32_t *out = numbers_of(gpu, "ask_converted", in, sizeof(in), ASK_COUNT(in), 12);

	if (out != NULL) {
		numbers_rows(a, out, ASK_COUNT(in), names, 12, 0, false);
	}
	return out != NULL;
}

static bool
put_whole(struct ask_gpu *gpu, struct ask_answer *a)
{
	static const char *const names[16] = { "a / b", "a % b", "signed /", "signed %", "mulhi", "signed mulhi", "64 bits: low", "64 bits: high", "clz", "popcount",
	    "reverse_bits", "extract_bits", "insert_bits", "shifts", "signed shift", "addsat, min, max" };
	uint32_t in[40][2], x = 0x12345678;
	const uint32_t *out;

	for (unsigned i = 0; i < 80; i++) {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		in[i / 2][i % 2] = i < 8 ? (const uint32_t[8]){ 0, 0, ~0u, 1, 0x80000000u, ~0u, 0x7fffffff, 0x7fffffff }[i] : x >> i % 29;
	}
	out = numbers_of(gpu, "ask_whole", in, sizeof(in), 40, 16);
	if (out != NULL) {
		numbers_rows(a, out, 40, names, 16, 0, false);
	}
	return out != NULL;
}

static const struct ask_question numbers_questions[] = {
	{ "store", "a shader reads a buffer and writes one: 1024 threads",
	    "nothing below can be right. Zeroes everywhere: the job ran without its registers, or the writes stay in the GPU's cache. The first 32 or 128 right: the grid", put_store, 0 },
	{ "where", "each thread is told its own place, group and index, in groups of 4 x 3 x 2, and in a grid whose last groups are smaller",
	    "the special registers or the grid's words (stream/pvr_grid.c)", put_where, 0 },
	{ "exact", "sums, products, the least and most, and roundings of floats, with NaN, infinity and numbers next to 0",
	    "one unit off: how the chip rounds. Only the 1e-39 pair: numbers next to 0 are taken as 0, which Metal allows. NaN: min and max choose another side", put_exact, 0 },
	{ "close", "divisions, roots, powers and sines", "up to 1e-3 is only less careful; more is a wrong lowering (compiler/nir/pvr_nir_numbers.c)", put_close, 0 },
	{ "halves", "MAD, ADD, MUL, MIN/MAX and comparisons that take and give halves by the fields of their formats, as nearly every shader of the interface now does",
	    "values of floats instead of halves: the format fields are something else. 0x7c00 against 0x7bff: what is too big becomes the biggest half, as on Apple's GPUs", put_halves, 0 },
	{ "converted", "floats to whole numbers of 8, 16 and 32 bits and back, too big and too small ones and NaN too, and the packings",
	    "0x80000000 or a number cut to its low bits: a conversion that has to be held in its range first (compiler/nir/pvr_nir_lower_convert.c)", put_converted, 0 },
	{ "whole", "divisions, products of 64 bits, shifts and fields of bits", "the instruction of that row", put_whole, 0 },
};

const struct ask_questions ask_about_numbers = { numbers_questions, ASK_COUNT(numbers_questions) };
