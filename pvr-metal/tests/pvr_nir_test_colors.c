/* SPDX-License-Identifier: MIT-0 */
/*
 * Colours on their way to a target: every format there is, written, read and blended in every way, against the sentences
 * of Metal's specification done in floats here.
 */
#include "pvr_nir_test_draw.h"

#include "util/format/u_format.h"

#define WIDTH   16u
#define HEIGHT  8u
#define PIXELS  (WIDTH * HEIGHT)

static struct run run;
static struct test_triangle triangle;
static uint32_t storage[PIXELS * 32u];

/* all of MTLPixelFormat that can be drawn to */
static const enum pipe_format color_formats[] = {
	PIPE_FORMAT_A8_UNORM, PIPE_FORMAT_R8_UNORM, PIPE_FORMAT_R8_SRGB, PIPE_FORMAT_R8_SNORM, PIPE_FORMAT_R8G8_UNORM, PIPE_FORMAT_R8G8_SNORM,
	PIPE_FORMAT_R8G8B8A8_UNORM, PIPE_FORMAT_R8G8B8A8_SRGB, PIPE_FORMAT_R8G8B8A8_SNORM, PIPE_FORMAT_B8G8R8A8_UNORM, PIPE_FORMAT_B8G8R8A8_SRGB,
	PIPE_FORMAT_R16_UNORM, PIPE_FORMAT_R16_SNORM, PIPE_FORMAT_R16_FLOAT, PIPE_FORMAT_R16G16_UNORM, PIPE_FORMAT_R16G16_SNORM,
	PIPE_FORMAT_R16G16_FLOAT, PIPE_FORMAT_R16G16B16A16_UNORM, PIPE_FORMAT_R16G16B16A16_SNORM, PIPE_FORMAT_R16G16B16A16_FLOAT,
	PIPE_FORMAT_B5G6R5_UNORM, PIPE_FORMAT_B5G5R5A1_UNORM, PIPE_FORMAT_A1B5G5R5_UNORM, PIPE_FORMAT_A4B4G4R4_UNORM, PIPE_FORMAT_R10G10B10A2_UNORM, PIPE_FORMAT_B10G10R10A2_UNORM, PIPE_FORMAT_R11G11B10_FLOAT,
	PIPE_FORMAT_R32_FLOAT, PIPE_FORMAT_R32G32_FLOAT, PIPE_FORMAT_R32G32B32A32_FLOAT,
	/* and those of whole numbers, which nothing blends */
	PIPE_FORMAT_R8_UINT, PIPE_FORMAT_R8_SINT, PIPE_FORMAT_R8G8_UINT, PIPE_FORMAT_R8G8B8A8_UINT, PIPE_FORMAT_R8G8B8A8_SINT,
	PIPE_FORMAT_R16_UINT, PIPE_FORMAT_R16_SINT, PIPE_FORMAT_R16G16_UINT, PIPE_FORMAT_R16G16B16A16_UINT, PIPE_FORMAT_R16G16B16A16_SINT,
	PIPE_FORMAT_R32_UINT, PIPE_FORMAT_R32_SINT, PIPE_FORMAT_R32G32_UINT, PIPE_FORMAT_R32G32B32A32_UINT, PIPE_FORMAT_R32G32B32A32_SINT,
	PIPE_FORMAT_R10G10B10A2_UINT,
};
#define FLOATS  30u

static struct run_area
color_area(void)
{
	return (struct run_area){ .width = WIDTH, .height = HEIGHT, .pixel = storage };
}

static unsigned
color_bits(enum pipe_format format)
{
	return util_format_description(format)->channel[0].size;
}

/* how far off a component may be: a step of what it is stored in */
static double
color_off(enum pipe_format format, double value)
{
	bool whole = util_format_is_unorm(format) || util_format_is_snorm(format);

	if (whole && !util_format_is_srgb(format) && color_bits(format) != 10) {
		/* six bits and less are bytes until the pixel leaves the core */
		return (util_format_get_blocksize(format) == 2 && color_bits(format) < 8 ? 1.0 / 255 : 1.0 / (double)((1u << (color_bits(format) - util_format_is_snorm(format))) - 1u)) * 0.51 + 1e-3;
	}
	return color_bits(format) == 32 ? fabs(value) * 1e-5 + 1e-5 : fabs(value) * 2e-3 + 2e-3;
}

/* -- written and read -- */

static enum glsl_base_type
color_type(enum pipe_format format)
{
	return util_format_is_pure_uint(format) ? GLSL_TYPE_UINT : util_format_is_pure_sint(format) ? GLSL_TYPE_INT : GLSL_TYPE_FLOAT;
}

/* what is less than nothing in R11G11B10 stays that until the pixel leaves the core */
static float
color_limited(enum pipe_format format, float f)
{
	return util_format_is_unorm(format) || util_format_is_srgb(format) ? CLAMP(f, 0.0f, 1.0f) : util_format_is_snorm(format) ? CLAMP(f, -1.0f, 1.0f) : f;
}

/* what is in there read by Metal's [[color(n)]], added up with a colour, and written */
static nir_def *
color_there(nir_builder *b, unsigned rt, enum glsl_base_type type)
{
	b->shader->info.fs.uses_fbfetch_output = true;
	return nir_load_output(b, 4, 32, nir_imm_int(b, 0), .base = 0, .dest_type = nir_get_nir_type_for_glsl_base_type(type) | 32,
	    .io_semantics = { .location = FRAG_RESULT_DATA0 + rt, .num_slots = 1, .fb_fetch_output = true });
}

static void
color_floats(enum pipe_format format, bool reads)
{
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "color: floats");
	struct pvr_fragment_state state = { 0 };
	struct run_area area = color_area();
	nir_def *in = nir_load_var(&b, test_in(&b, VARYING_SLOT_VAR0, glsl_vec4_type(), INTERP_MODE_NOPERSPECTIVE));
	float before[PIXELS][4];

	test_target(&state, 0, PIPE_FORMAT_R32_UINT);           /* one in front, that nobody writes to */
	area.pixel_words = test_target(&state, 1, format);
	test_triangle(&triangle);
	for (unsigned k = 0; k < 4 * 3; k++) {
		triangle.value[VARYING_SLOT_VAR0][k / 3][k % 3] *= 0.25f;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		const float color[4] = { test_float(0, 1), test_float(0, 1), test_float(0, 1), test_float(0, 1) };
		uint32_t *words = storage + i * area.pixel_words;

		words[0] = 0x1234567;
		test_storage_put(format, words + 1, color);
		test_storage_get(format, words + 1, before[i]);
	}
	if (reads) {
		in = nir_fadd(&b, in, nir_fmul_imm(&b, color_there(&b, 1, GLSL_TYPE_FLOAT), 0.5));
	}
	test_give(&b, FRAG_RESULT_DATA0 + 1, in, GLSL_TYPE_FLOAT);
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	test_check(run.program.fragment.reads_pixel == reads, "color: whether it reads the pixel", run.program.fragment.reads_pixel, reads);
	for (unsigned i = 0; i < PIXELS; i++) {
		float got[4];

		test_storage_get(format, storage + i * area.pixel_words + 1, got);
		test_check(storage[i * area.pixel_words] == 0x1234567, "color: the target beside", storage[i * area.pixel_words], 0x1234567);
		for (unsigned k = 0; k < 4; k++) {
			bool has = test_storage_has(format, k);
			/* one that only has alpha has nothing else for a shader either */
			float there = util_format_is_alpha(format) && k < 3 ? 0.0f : before[i][k];
			double want = test_linear(triangle.value[VARYING_SLOT_VAR0][k], i % WIDTH + 0.5, i / WIDTH + 0.5) + (reads ? 0.5 * (double)there : 0.0);

			if (has) {
				want = (double)color_limited(format, (float)want);
				test_near(fui(got[k]), want, color_off(format, want), util_format_name(format));
			}
		}
	}
}

/* bit by bit: a number and what is there */
static void
color_numbers(enum pipe_format format)
{
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "color: numbers");
	struct pvr_fragment_state state = { 0 };
	struct run_area area = color_area();
	enum glsl_base_type type = color_type(format);
	uint32_t before[PIXELS][4], add[4];
	nir_def *in = nir_load_var(&b, test_in(&b, VARYING_SLOT_VAR0, glsl_vector_type(type, 4), INTERP_MODE_FLAT)), *sum;

	area.pixel_words = test_target(&state, 0, format);
	test_triangle(&triangle);
	for (unsigned i = 0; i < PIXELS * area.pixel_words; i++) {
		storage[i] = test_random();
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		util_format_unpack_rgba(format, before[i], storage + i * area.pixel_words, 1);
	}
	for (unsigned k = 0; k < 4; k++) {
		add[k] = test_random() % 8u;
		triangle.value[VARYING_SLOT_VAR0][k][0] = uif(add[k]);
	}
	/* small enough for any of them */
	sum = nir_iadd(&b, in, nir_iand_imm(&b, color_there(&b, 0, type), 0x77));
	test_give(&b, FRAG_RESULT_DATA0, nir_iand_imm(&b, sum, type == GLSL_TYPE_INT ? 0x7f : 0xff), type);
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		uint32_t got[4];

		util_format_unpack_rgba(format, got, storage + i * area.pixel_words, 1);
		for (unsigned k = 0; k < util_format_get_nr_components(format); k++) {
			uint32_t want = (add[k] + (before[i][k] & 0x77)) & (type == GLSL_TYPE_INT ? 0x7f : 0xff);

			want = format == PIPE_FORMAT_R10G10B10A2_UINT && k == 3 ? MIN2(want, 3) : want;
			test_check(got[k] == want, util_format_name(format), got[k], want);
		}
	}
}

/* -- blended -- */

static const enum pipe_blendfactor color_factors[] = {
	PIPE_BLENDFACTOR_ZERO, PIPE_BLENDFACTOR_ONE, PIPE_BLENDFACTOR_SRC_COLOR, PIPE_BLENDFACTOR_INV_SRC_COLOR, PIPE_BLENDFACTOR_SRC_ALPHA,
	PIPE_BLENDFACTOR_INV_SRC_ALPHA, PIPE_BLENDFACTOR_DST_COLOR, PIPE_BLENDFACTOR_INV_DST_COLOR, PIPE_BLENDFACTOR_DST_ALPHA,
	PIPE_BLENDFACTOR_INV_DST_ALPHA, PIPE_BLENDFACTOR_SRC_ALPHA_SATURATE, PIPE_BLENDFACTOR_CONST_COLOR, PIPE_BLENDFACTOR_INV_CONST_COLOR,
	PIPE_BLENDFACTOR_CONST_ALPHA, PIPE_BLENDFACTOR_INV_CONST_ALPHA, PIPE_BLENDFACTOR_SRC1_COLOR, PIPE_BLENDFACTOR_INV_SRC1_COLOR,
	PIPE_BLENDFACTOR_SRC1_ALPHA, PIPE_BLENDFACTOR_INV_SRC1_ALPHA,
};

/* a colour, the shader's second one, what is there, and the pipeline's */
struct color_four {
	float s[4], s1[4], d[4], c[4];
};

static float
color_factor(enum pipe_blendfactor how, const struct color_four *f, unsigned k)
{
	switch (how) {
	case PIPE_BLENDFACTOR_ZERO: return 0.0f;
	case PIPE_BLENDFACTOR_ONE: return 1.0f;
	case PIPE_BLENDFACTOR_SRC_COLOR: return f->s[k];
	case PIPE_BLENDFACTOR_INV_SRC_COLOR: return 1.0f - f->s[k];
	case PIPE_BLENDFACTOR_SRC_ALPHA: return f->s[3];
	case PIPE_BLENDFACTOR_INV_SRC_ALPHA: return 1.0f - f->s[3];
	case PIPE_BLENDFACTOR_DST_COLOR: return f->d[k];
	case PIPE_BLENDFACTOR_INV_DST_COLOR: return 1.0f - f->d[k];
	case PIPE_BLENDFACTOR_DST_ALPHA: return f->d[3];
	case PIPE_BLENDFACTOR_INV_DST_ALPHA: return 1.0f - f->d[3];
	case PIPE_BLENDFACTOR_SRC_ALPHA_SATURATE: return k == 3 ? 1.0f : MIN2(f->s[3], 1.0f - f->d[3]);
	case PIPE_BLENDFACTOR_CONST_COLOR: return f->c[k];
	case PIPE_BLENDFACTOR_INV_CONST_COLOR: return 1.0f - f->c[k];
	case PIPE_BLENDFACTOR_CONST_ALPHA: return f->c[3];
	case PIPE_BLENDFACTOR_INV_CONST_ALPHA: return 1.0f - f->c[3];
	case PIPE_BLENDFACTOR_SRC1_COLOR: return f->s1[k];
	case PIPE_BLENDFACTOR_INV_SRC1_COLOR: return 1.0f - f->s1[k];
	case PIPE_BLENDFACTOR_SRC1_ALPHA: return f->s1[3];
	default: return 1.0f - f->s1[3];
	}
}

static float
color_blended(const nir_lower_blend_rt *how, const struct color_four *f, unsigned k)
{
	const nir_lower_blend_channel *c = k == 3 ? &how->alpha : &how->rgb;
	float a = f->s[k] * color_factor(c->src_factor, f, k), b = f->d[k] * color_factor(c->dst_factor, f, k);

	switch (c->func) {
	case PIPE_BLEND_ADD: return a + b;
	case PIPE_BLEND_SUBTRACT: return a - b;
	case PIPE_BLEND_REVERSE_SUBTRACT: return b - a;
	case PIPE_BLEND_MIN: return MIN2(f->s[k], f->d[k]);
	default: return MAX2(f->s[k], f->d[k]);
	}
}

static nir_lower_blend_channel
color_channel(bool second)
{
	unsigned n = ARRAY_SIZE(color_factors) - (second ? 0u : 4u);

	return (nir_lower_blend_channel){ test_random() % 5u, color_factors[test_random() % n], color_factors[test_random() % n] };
}

static void
color_blend_check(const struct pvr_target *target, const float before[4], unsigned i, unsigned words)
{
	enum pipe_format format = target->blend.format;
	struct color_four f;
	float got[4];

	test_storage_get(format, storage + i * words + target->at, got);
	memcpy(f.d, before, sizeof(f.d));
	for (unsigned k = 0; k < 4; k++) {
		f.s[k] = color_limited(format, (float)test_linear(triangle.value[VARYING_SLOT_VAR0][k], i % WIDTH + 0.5, i / WIDTH + 0.5));
		f.s1[k] = color_limited(format, (float)test_linear(triangle.value[VARYING_SLOT_VAR1][k], i % WIDTH + 0.5, i / WIDTH + 0.5));
		f.c[k] = color_limited(format, run.blend[k]);
	}
	for (unsigned k = 0; k < 4; k++) {
		bool has = test_storage_has(format, k);
		double want = (double)color_limited(format, color_blended(&target->blend, &f, k));

		if (has && (target->blend.colormask >> k & 1u) == 0) {
			test_check(fui(got[k]) == fui(before[k]), "color: one that is not written", fui(got[k]), fui(before[k]));
		} else if (has) {
			test_near(fui(got[k]), want, 3.0 * color_off(format, want), util_format_name(format));
		}
	}
}

/* `second`: the shader gives target 0 a second colour. Otherwise there is another target behind it */
static void
color_blend(enum pipe_format format, bool second)
{
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "color: blended");
	struct pvr_fragment_state state = { 0 };
	struct run_area area = color_area();
	nir_def *in[2];
	unsigned targets = second ? 1 : 2;
	float before[2][PIXELS][4];

	for (unsigned rt = 0; rt < targets; rt++) {
		area.pixel_words = test_target(&state, rt, rt == 0 ? format : color_formats[test_random() % FLOATS]);
		state.target[rt].blend.rgb = color_channel(second);
		state.target[rt].blend.alpha = color_channel(second);
		state.target[rt].blend.colormask = test_random() % 2u != 0 ? 0xf : test_random() % 16u;
	}
	test_triangle(&triangle);
	for (unsigned k = 0; k < 4; k++) {
		run.blend[k] = test_float(0.0f, 1.25f);
		for (unsigned v = 0; v < 6; v++) {
			triangle.value[VARYING_SLOT_VAR0 + v / 3][k][v % 3] = test_float(-0.25f, 1.25f);
		}
	}
	for (unsigned i = 0; i < PIXELS * targets; i++) {
		const float color[4] = { test_float(0, 1), test_float(0, 1), test_float(0, 1), test_float(0, 1) };
		uint32_t *words = storage + i / targets * area.pixel_words + state.target[i % targets].at;

		test_storage_put(state.target[i % targets].blend.format, words, color);
		test_storage_get(state.target[i % targets].blend.format, words, before[i % targets][i / targets]);
	}
	for (unsigned k = 0; k < 2; k++) {
		in[k] = nir_load_var(&b, test_in(&b, VARYING_SLOT_VAR0 + k, glsl_vec4_type(), INTERP_MODE_NOPERSPECTIVE));
	}
	test_give(&b, FRAG_RESULT_DATA0, in[0], GLSL_TYPE_FLOAT);
	if (second) {
		nir_variable *out = test_out(&b, FRAG_RESULT_DATA0, glsl_vec4_type());

		out->data.index = 1;
		nir_store_var(&b, out, in[1], 0xf);
	} else {
		test_give(&b, FRAG_RESULT_DATA0 + 1, in[0], GLSL_TYPE_FLOAT);
	}
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS * targets; i++) {
		color_blend_check(&state.target[i % targets], before[i % targets][i / targets], i / targets, area.pixel_words);
	}
}

/* what is in an image of alpha alone is its alpha to a shader too, with nothing here that a limit could hide */
static void
color_alpha_read(void)
{
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "color: alpha read");
	struct pvr_fragment_state state = { 0 };
	struct run_area area = color_area();
	const float there[4] = { 0, 0, 0, 0.5f };

	area.pixel_words = test_target(&state, 0, PIPE_FORMAT_A8_UNORM);
	for (unsigned i = 0; i < PIXELS; i++) {
		test_storage_put(PIPE_FORMAT_A8_UNORM, storage + i * area.pixel_words, there);
	}
	test_give(&b, FRAG_RESULT_DATA0, nir_fmul_imm(&b, color_there(&b, 0, GLSL_TYPE_FLOAT), 0.5), GLSL_TYPE_FLOAT);
	test_triangle(&triangle);
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		float got[4];

		test_storage_get(PIPE_FORMAT_A8_UNORM, storage + i * area.pixel_words, got);
		test_near(fui(got[3]), 0.25, 0.01, "color: alpha read");
	}
}

/* an alpha below nothing, where a target has none: "saturate" is then that alpha, and not 0 */
static void
color_alpha_below(enum pipe_format format)
{
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "color: an alpha below nothing");
	struct pvr_fragment_state state = { 0 };
	struct run_area area = color_area();
	const float there[4] = { 0.5f, 0.25f, 0.75f, 1.0f };
	float before[4];

	area.pixel_words = test_target(&state, 0, format);
	state.target[0].blend.rgb = (nir_lower_blend_channel){ PIPE_BLEND_ADD, PIPE_BLENDFACTOR_SRC_ALPHA_SATURATE, PIPE_BLENDFACTOR_ONE };
	test_triangle(&triangle);
	for (unsigned v = 0; v < 3; v++) {
		for (unsigned k = 0; k < 4; k++) {
			triangle.value[VARYING_SLOT_VAR0][k][v] = k == 3 ? -0.25f : 0.5f;
		}
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		test_storage_put(format, storage + i * area.pixel_words, there);
	}
	test_storage_get(format, storage, before);
	test_give(&b, FRAG_RESULT_DATA0, nir_load_var(&b, test_in(&b, VARYING_SLOT_VAR0, glsl_vec4_type(), INTERP_MODE_NOPERSPECTIVE)), GLSL_TYPE_FLOAT);
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		color_blend_check(&state.target[0], before, i, area.pixel_words);
	}
}

/* -- whether what is behind a fragment matters -- */

static void
color_through(void)
{
	enum { PLAIN, BLENDED, MASKED, BESIDE, READ, UNWRITTEN, WAYS };

	for (unsigned way = PLAIN; way < WAYS; way++) {
		nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "color: through");
		struct pvr_fragment_state state = { 0 };
		struct run_area area = color_area();
		nir_def *in = nir_load_var(&b, test_in(&b, VARYING_SLOT_VAR0, glsl_vec4_type(), INTERP_MODE_SMOOTH));

		area.pixel_words = test_target(&state, 0, PIPE_FORMAT_R8G8B8A8_UNORM);
		if (way == BLENDED) {
			state.target[0].blend.rgb.dst_factor = PIPE_BLENDFACTOR_ONE;
		} else if (way == MASKED) {
			state.target[0].blend.colormask = 7;
		} else if (way == BESIDE) {
			area.pixel_words = test_target(&state, 1, PIPE_FORMAT_R8G8B8A8_UNORM);
			test_give(&b, FRAG_RESULT_DATA0 + 1, in, GLSL_TYPE_FLOAT);
		} else if (way == READ) {
			in = nir_fadd(&b, in, color_there(&b, 0, GLSL_TYPE_FLOAT));
		}
		if (way != UNWRITTEN) {
			test_give(&b, FRAG_RESULT_DATA0, in, GLSL_TYPE_FLOAT);
		}
		test_triangle(&triangle);
		if (test_fragments(&b, &state, &run, &triangle, &area)) {
			test_check(run.program.fragment.through == (way != PLAIN), "color: whether what is behind matters", run.program.fragment.through, way);
		}
	}
}

/* -- halves, and nothing at all -- */

static void
color_halves(void)
{
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "color: halves");
	struct pvr_fragment_state state = { 0 };
	struct run_area area = color_area();
	nir_def *in = nir_load_var(&b, test_in(&b, VARYING_SLOT_VAR0, glsl_vector_type(GLSL_TYPE_FLOAT16, 4), INTERP_MODE_SMOOTH));

	area.pixel_words = test_target(&state, 0, PIPE_FORMAT_R16G16B16A16_FLOAT);
	test_give(&b, FRAG_RESULT_DATA0, nir_fmul_imm(&b, in, 2.0), GLSL_TYPE_FLOAT16);
	test_give(&b, FRAG_RESULT_DATA0 + 3, in, GLSL_TYPE_FLOAT16);    /* a target the pass has not */
	test_triangle(&triangle);
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	test_check(run.program.fragment.targets == 1, "color: only what is there", run.program.fragment.targets, 1);
	for (unsigned i = 0; i < PIXELS; i++) {
		float got[4];

		test_storage_get(PIPE_FORMAT_R16G16B16A16_FLOAT, storage + i * area.pixel_words, got);
		for (unsigned k = 0; k < 4; k++) {
			double want = 2 * test_smooth(&triangle, triangle.value[VARYING_SLOT_VAR0][k], i % WIDTH, i / WIDTH);

			test_near(fui(got[k]), want, fabs(want) * 3e-3 + 1e-2, "color: a half");
		}
	}
}

void
test_colors(void)
{
	for (unsigned i = 0; i < ARRAY_SIZE(color_formats); i++) {
		if (i >= FLOATS) {
			color_numbers(color_formats[i]);
			continue;
		}
		color_floats(color_formats[i], false);
		color_floats(color_formats[i], true);
		for (unsigned n = 0; n < 24; n++) {
			color_blend(color_formats[i], n % 4u == 3);
		}
	}
	color_alpha_read();
	color_alpha_below(PIPE_FORMAT_R16_FLOAT);
	color_alpha_below(PIPE_FORMAT_R16G16_FLOAT);
	color_alpha_below(PIPE_FORMAT_R11G11B10_FLOAT);
	color_alpha_below(PIPE_FORMAT_R32G32_FLOAT);
	color_through();
	color_halves();
}
