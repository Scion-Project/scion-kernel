/* SPDX-License-Identifier: MIT-0 */
/* The kernels tests/air/make.py writes, their answers against the same sums in C. */
#include "pvr_nir_test_textures.h"

#include "util/format_r11g11b10f.h"
#include "util/format_rgb9e5.h"

#include <math.h>

#define MORE_THREADS    64u
#define MORE_WORDS      64u             /* a thread's answers; its questions are eight */

static struct run run;
static unsigned more_at;                /* the next answer of the thread that is looked at */
static const uint32_t *more_out;

static void
more_whole(const char *what, uint32_t want)
{
	uint32_t got = more_out[more_at++];

	test_check(got == want, what, got, want);
}

static void
more_real(const char *what, double want, double beside)
{
	float got = uif(more_out[more_at++]);

	test_check(fabs((double)got - want) <= beside * (fabs(want) + 0.01), what, fui(got), fui((float)want));
}

static uint32_t
more_reversed(uint32_t v, unsigned bits)
{
	uint32_t r = 0;

	for (unsigned i = 0; i < bits; i++) {
		r |= (v >> i & 1u) << (bits - 1u - i);
	}
	return r;
}

static uint32_t
more_clamped(int64_t v, int64_t least, int64_t most)
{
	return (uint32_t)(v < least ? least : v > most ? most : v);
}

static uint32_t
more_field(float v, float least, unsigned most)
{
	float x = v < least ? least : v > 1.0f ? 1.0f : v;

	return (uint32_t)(int32_t)rintf(x * (float)most);
}

static void
more_pixels(uint32_t a, const float x[4])
{
	const unsigned width[4] = { 10, 10, 10, 2 };
	uint32_t plain = 0, minus = 0;
	float small[3];

	for (unsigned i = 0; i < 4; i++) {
		plain |= more_field(x[i], 0.0f, (1u << width[i]) - 1u) << 10 * i;
		minus |= (more_field(x[i], -1.0f, (1u << (width[i] - 1u)) - 1u) & ((1u << width[i]) - 1u)) << 10 * i;
	}
	more_whole("pack rgb10a2", plain);
	more_whole("pack snorm rgb10a2", minus);
	more_whole("pack rgb9e5", float3_to_rgb9e5(x));
	for (unsigned i = 0; i < 4; i++) {
		more_real("unpack rgb10a2", (a >> 10 * i & ((1u << width[i]) - 1u)) / (double)((1u << width[i]) - 1u), 1e-6);
	}
	for (unsigned i = 0; i < 4; i++) {
		int32_t field = (int32_t)(a << (32u - 10u * i - width[i])) >> (32u - width[i]);

		more_real("unpack snorm rgb10a2", fmax(field / (double)((1u << (width[i] - 1u)) - 1u), -1.0), 1e-6);
	}
	rgb9e5_to_float3(a, small);
	for (unsigned i = 0; i < 3; i++) {
		more_real("unpack rgb9e5", small[i], 1e-6);
	}
}

static void
more_of_quads(const uint32_t *in, unsigned thread, uint32_t mask)
{
	unsigned lane = thread % 4u;
	const uint32_t *quad = in + 8u * (thread - lane);
	uint32_t sum = 0, product = 1, odd = 0;

	more_whole("quad_shuffle_xor", quad[8u * (lane ^ (mask & 3u))]);
	for (unsigned k = 0; k < 4; k++) {
		odd |= (quad[8u * k] & 1u) << k;
		sum += k < lane ? quad[8u * k] : 0;
		product *= k < lane ? quad[8u * k] : 1u;
	}
	more_whole("quad_prefix_inclusive_sum", sum + quad[8u * lane]);
	more_whole("quad_prefix_inclusive_product", product * quad[8u * lane]);
	more_whole("quad_prefix_exclusive_sum", sum);
	more_whole("quad_prefix_exclusive_product", product);
	more_whole("quad_active_threads_mask", 15);
	more_whole("quad_ballot", odd);
}

static void
more_of_one(const uint32_t *in, unsigned thread)
{
	const uint32_t *ask = in + 8u * thread, a = ask[0], b = ask[1], c = ask[2];
	const uint64_t both = (uint64_t)a << 32 | b;
	const uint32_t shorts = (a & 0xffffu) << 16 | (b & 0xffffu);
	const double pi = 3.14159265358979323846;
	const int32_t sa = (int32_t)a, sb = (int32_t)b, sc = (int32_t)c;
	float x[4];

	memcpy(x, ask + 4, sizeof(x));
	more_out = (const uint32_t *)run.buffer[0] + MORE_WORDS * thread;
	more_at = 0;
	more_whole("fshl", (uint32_t)(both << c % 32u >> 32));
	more_whole("fshr", (uint32_t)(both >> c % 32u));
	more_whole("fshl of 16 bits", shorts << c % 16u >> 16);
	more_whole("bitreverse", more_reversed(a, 32));
	more_whole("reverse_bits of 16", more_reversed(a & 0xffffu, 16));
	more_whole("bswap", __builtin_bswap32(a));
	more_whole("ctpop", (uint32_t)__builtin_popcount(a));
	more_whole("minnum", fui(fminf(x[0], x[1])));
	more_whole("maxnum", fui(fmaxf(x[0], x[1])));
	more_whole("abs", sa < 0 ? 0u - a : a);
	more_whole("usub.sat", a > b ? a - b : 0);
	more_whole("uadd.sat", more_clamped((int64_t)a + b, 0, UINT32_MAX));
	more_whole("ssub.sat", more_clamped((int64_t)sa - sb, INT32_MIN, INT32_MAX));
	more_whole("sadd.sat", more_clamped((int64_t)sa + sb, INT32_MIN, INT32_MAX));
	more_real("asinh", asinh(x[0]), 1e-4);
	more_real("acosh", acosh(1.0f + fabsf(x[0])), 1e-4);
	more_real("atanh", atanh(x[1]), 1e-4);
	more_real("tanpi", tan(pi * (x[0] - rint(x[0]))), 1e-3);
	more_real("asinh of a half", asinh(x[0]), 2e-3);
	more_whole("max3", (uint32_t)MAX3(sa, sb, sc));
	more_whole("min3", MIN3(a, b, c));
	more_whole("mad24", (a & 0xffffffu) * (b & 0xffffffu) + c);
	more_whole("rhadd", ((a & 0xffffu) + (b & 0xffffu) + 1u) >> 1);
	more_whole("hadd", (uint32_t)(((int64_t)sa + sb) >> 1));
	more_whole("get_simdgroup_size", 32);
	more_whole("get_local_size", run.local[0]);
	more_whole("get_thread_index_in_simdgroup", thread % run.local[0] % 32u);
	more_whole("get_simdgroup_index_in_threadgroup", thread % run.local[0] / 32u);
	more_of_quads(in, thread, in[3]);
	more_pixels(a, x);
}

static float
more_between(float least, float most)
{
	return least + (most - least) * (float)(test_random() % 65536u) / 65536.0f;
}

static void
more_sums(nir_builder *b)
{
	uint32_t *in = (uint32_t *)run.buffer[1];

	run.local[0] = MORE_THREADS;            /* two SIMD-groups */
	for (unsigned i = 0; i < MORE_THREADS; i++) {
		float *x = (float *)in + 8u * i + 4;

		for (unsigned k = 0; k < 4; k++) {
			in[8 * i + k] = test_random() >> (test_random() % 4u == 0 ? test_random() % 32u : 0);
		}
		x[0] = i % 8 == 5 ? more_between(-0.001f, 0.001f) : more_between(-20.0f, 20.0f);
		x[1] = i % 8 == 6 ? more_between(-0.001f, 0.001f) : more_between(-0.99f, 0.99f);
		x[2] = more_between(-1.3f, 1.3f);
		x[3] = more_between(-1.3f, 1.3f);
		/* where tan(pi x) is steep a little is much */
		if (fabsf(fabsf(x[0] - rintf(x[0])) - 0.5f) < 0.01f) {
			x[0] += 0.02f;
		}
	}
	if (!test_run(b, &run)) {
		return;
	}
	for (unsigned i = 0; i < MORE_THREADS; i++) {
		more_of_one(in, i);
	}
}

/* pvr_slots_cs: in[2 * thread] * (thread + 3) and in[2 * thread + 1] * 7 */
static void
more_slots(nir_builder *b)
{
	const uint32_t *out = (const uint32_t *)run.buffer[0], *in = (const uint32_t *)run.buffer[1];

	run.groups[0] = 2;
	run.local[0] = MORE_THREADS / 2u;
	for (unsigned i = 0; i < 2u * MORE_THREADS; i++) {
		((uint32_t *)run.buffer[1])[i] = test_random();
	}
	if (!test_run(b, &run)) {
		return;
	}
	for (unsigned i = 0; i < MORE_THREADS; i++) {
		test_check(out[2 * i] == in[2 * i] * (i + 3u), "a place in a place", out[2 * i], in[2 * i] * (i + 3u));
		test_check(out[2 * i + 1] == in[2 * i + 1] * 7u, "what the caller changed", out[2 * i + 1], in[2 * i + 1] * 7u);
	}
}

/* pvr_levels_cs: thread (x, y) stores to texel (x / 8, y) of level x % 8, of which there are five */
static void
more_levels(nir_builder *b)
{
	enum { LEVELS = 5 };

	run.groups[0] = 8;
	run.groups[1] = 1;
	run.local[0] = 8;
	run.local[1] = 8;
	test_image(&run, 0, GLSL_SAMPLER_DIM_2D, false, PVR_PIXEL_RGBA32_FLOAT, LEVELS);
	if (!test_run(b, &run)) {
		return;
	}
	for (uint32_t level = 0; level < LEVELS; level++) {
		for (uint32_t i = 0; i < u_minify(32, level) * u_minify(16, level); i++) {
			uint32_t x = i % u_minify(32, level), y = i / u_minify(32, level);
			bool stored = x < 8 && y < 8;
			const float want[4] = { (float)(stored ? x : 0), (float)(stored ? y : 0), (float)(stored ? level : 0), stored ? 77.0f : 0.0f };
			const float *got = (const float *)test_texel(&run, 0, level, x, y, 0, 0);

			test_check(memcmp(got, want, sizeof(want)) == 0, "a texel of a level", fui(got[2]), fui(want[2]));
		}
	}
}

/* pvr_depths_cs: every texel of a depth texture, its size, and the width of its second level */
static void
more_depths(nir_builder *b)
{
	const uint32_t *out = (const uint32_t *)run.buffer[0];

	run.groups[0] = 1;
	run.local[0] = 32;
	run.local[1] = 16;
	test_image(&run, 0, GLSL_SAMPLER_DIM_2D, false, PVR_PIXEL_DEPTH32_FLOAT, 2);
	for (unsigned i = 0; i < sizeof(run.texels[0]) / 4u; i++) {
		((float *)run.texels[0])[i] = more_between(0.0f, 1.0f);
	}
	if (!test_run(b, &run)) {
		return;
	}
	for (uint32_t i = 0; i < 32u * 16u; i++) {
		uint32_t want;

		memcpy(&want, test_texel(&run, 0, 0, i % 32u, i / 32u, 0, 0), 4);
		test_check(out[4 * i] == want, "a depth", out[4 * i], want);
		test_check(out[4 * i + 1] == 32 && out[4 * i + 2] == 16 && out[4 * i + 3] == 16, "the size of a depth texture", out[4 * i + 1], 32);
	}
}

/* pvr_tallies_cs: quarters, so that a sum is the same in whatever order it is made */
static void
more_tallies(nir_builder *b)
{
	const float *out = (const float *)run.buffer[0];
	float *in = (float *)run.buffer[1], want[16] = { 0 };

	run.groups[0] = 2;
	run.local[0] = MORE_THREADS / 2u;
	for (unsigned i = 0; i < MORE_THREADS; i++) {
		in[i] = (float)((int)(test_random() % 2001u) - 1000) / 4.0f;
		want[i % 4] += in[i];
		want[4 + i % 4] -= in[i];
		want[8 + i % 4] = MAX2(want[8 + i % 4], in[i]);
		want[12 + i % 4] = MIN2(want[12 + i % 4], in[i]);
	}
	if (!test_run(b, &run)) {
		return;
	}
	for (unsigned i = 0; i < 16; i++) {
		test_check(out[i] == want[i], "a tally of floats", fui(out[i]), fui(want[i]));
	}
	for (unsigned i = 0; i < MORE_THREADS; i++) {
		test_check(out[64 + i] == 2.0f * in[i], "a float added twice", fui(out[64 + i]), fui(2.0f * in[i]));
		test_check(out[128 + i] == in[i], "what an addition found", fui(out[128 + i]), fui(in[i]));
	}
}

/* pvr_samplers_cs: a quarter of the way to the next texel, by turns through its nearest and its linear samplers */
static void
more_samplers(nir_builder *b)
{
	enum { LOOKS = 20 };
	const float *out = (const float *)run.buffer[0];

	run.local[0] = run.local[1] = 8;
	test_image(&run, 0, GLSL_SAMPLER_DIM_2D, false, PVR_PIXEL_RGBA32_FLOAT, 1);
	run.sampler[0] = test_sampler(false);
	run.sampler[1] = test_sampler(true);
	for (unsigned i = 0; i < sizeof(run.texels[0]) / 4u; i++) {
		((float *)run.texels[0])[i] = (float)(test_random() % 1000u);
	}
	if (!test_run(b, &run)) {
		return;
	}
	for (uint32_t i = 0; i < 64u * LOOKS; i++) {
		uint32_t x = i / LOOKS % 8u, y = i / LOOKS / 8u;
		float is, next, want;

		memcpy(&is, test_texel(&run, 0, 0, x, y, 0, 0), 4);
		memcpy(&next, test_texel(&run, 0, 0, x + 1u, y, 0, 0), 4);
		want = i % 2u ? is * 0.75f + next * 0.25f : is;
		test_check(fabsf(out[i] - want) < 0.01f, "a sampler of the shader's own", fui(out[i]), fui(want));
	}
}

/* the texel a clamped sampler finds there, and how much of it a bicubic one takes `f` behind the second of four */
static float
more_edge(unsigned n, int x, int y, uint32_t layer)
{
	float is;

	memcpy(&is, test_texel(&run, n, 0, (uint32_t)CLAMP(x, 0, 31), (uint32_t)CLAMP(y, 0, 15), 0, layer), 4);
	return is;
}

static float
more_catmull_rom(int k, float f)
{
	float d = fabsf((float)(k - 1) - f);

	return d <= 1.0f ? ((1.5f * d - 2.5f) * d) * d + 1.0f : ((-0.5f * d + 2.5f) * d - 4.0f) * d + 2.0f;
}

/* pvr_bicubic_cs: sixteen texels by Catmull and Rom's weights, whatever way the shader takes them */
static void
more_bicubic(nir_builder *b)
{
	const float *out = (const float *)run.buffer[0];

	run.groups[0] = run.groups[1] = 1;
	run.local[0] = 32;
	run.local[1] = 32;
	test_image(&run, 0, GLSL_SAMPLER_DIM_2D, false, PVR_PIXEL_RGBA32_FLOAT, 2);
	test_image(&run, 1, GLSL_SAMPLER_DIM_2D, true, PVR_PIXEL_RGBA32_FLOAT, 2);
	for (unsigned i = 0; i < sizeof(run.sampler) / sizeof(run.sampler[0]); i++) {
		run.sampler[i] = test_sampler(true);
	}
	run.sampler[1].texels = true;
	for (unsigned n = 0; n < 2; n++) {
		for (unsigned i = 0; i < sizeof(run.texels[n]) / 4u; i++) {
			((float *)run.texels[n])[i] = (float)(test_random() % 100u);
		}
	}
	if (!test_run(b, &run)) {
		return;
	}
	for (uint32_t i = 0; i < 2u * 32u * 32u; i++) {
		unsigned layered = i % 2u;
		float x = (float)(i / 2u % 32u) * 1.125f - 1.0f + (layered ? 3.0f : 0.0f) - 0.5f;
		float y = (float)(i / 64u) * 0.5625f - 1.0f - (layered ? 2.0f : 0.0f) - 0.5f;
		float want = 0.0f;

		for (int k = 0; k < 16; k++) {
			want += more_edge(layered, (int)floorf(x) - 1 + k % 4, (int)floorf(y) - 1 + k / 4, layered ? 2 : 0) *
				more_catmull_rom(k % 4, x - floorf(x)) * more_catmull_rom(k / 4, y - floorf(y));
		}
		test_check(fabsf(out[i] - want) < 0.02f, layered ? "a layer through a bicubic sampler" : "a bicubic sampler", fui(out[i]), fui(want));
	}
}

/* pvr_returned_cs: a function of the shader gives back a matrix, a struct in the struct and bytes nobody wrote */
static void
more_returned(nir_builder *b)
{
	enum { NUMBERS = 11 };
	const uint32_t *out = (const uint32_t *)run.buffer[0];
	float *in = (float *)run.buffer[1];

	run.groups[0] = 2;
	run.local[0] = MORE_THREADS / 2u;
	for (unsigned i = 0; i < MORE_THREADS; i++) {
		in[i] = (float)(test_random() % 2001u) - 1000.0f;
	}
	if (!test_run(b, &run)) {
		return;
	}
	for (uint32_t i = 0; i < MORE_THREADS * NUMBERS; i++) {
		uint32_t thread = i / NUMBERS, n = i % NUMBERS;
		uint32_t want = n < 9u ? fui(in[thread] * (float)(n + 1u)) : n == 9u ? thread : fui(-in[thread]);

		test_check(out[i] == want, n < 9u ? "a matrix given back" : "a struct in a struct given back", out[i], want);
	}
}

bool
test_more(const char *file, nir_builder *b)
{
	static const struct { const char *name; void (*test)(nir_builder *b); } kernels[] = {
		{ "pvr_more_cs", more_sums }, { "pvr_slots_cs", more_slots }, { "pvr_levels_cs", more_levels }, { "pvr_depths_cs", more_depths },
		{ "pvr_tallies_cs", more_tallies }, { "pvr_samplers_cs", more_samplers },
		{ "pvr_bicubic_cs", more_bicubic }, { "pvr_returned_cs", more_returned },
	};

	for (unsigned i = 0; i < ARRAY_SIZE(kernels); i++) {
		if (strstr(file, kernels[i].name) != NULL) {
			memset(&run, 0, sizeof(run));
			run.groups[0] = run.groups[1] = run.groups[2] = run.local[1] = run.local[2] = 1;
			kernels[i].test(b);
			return true;
		}
	}
	return false;
}
