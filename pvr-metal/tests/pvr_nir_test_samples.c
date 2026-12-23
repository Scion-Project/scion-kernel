/* SPDX-License-Identifier: MIT-0 */
/*
 * Fragments of pixels with several samples: which sample a shader is told it is, where in the pixel its inputs are worked
 * out, whether its program says that it has to run once for each, and what is refused because nobody has seen it.
 */
#include "pvr_nir_test_draw.h"

#define WIDTH   8u
#define HEIGHT  6u
#define PIXELS  (WIDTH * HEIGHT)
#define SAMPLES 4u
#define VAR(n)  (VARYING_SLOT_VAR0 + (n))

static struct run run;
static struct test_triangle triangle;
static uint32_t storage[PIXELS * SAMPLES * 12u];

static struct pvr_fragment_state
samples_state(struct run_area *area)
{
	struct pvr_fragment_state state = { .samples_log2 = 2 };

	*area = (struct run_area){ .width = WIDTH, .height = HEIGHT, .pixel = storage, .samples = SAMPLES };
	for (unsigned i = 0; i < 3; i++) {
		area->pixel_words = test_target(&state, i, PIPE_FORMAT_R32G32B32A32_UINT);
	}
	test_triangle(&triangle);
	return state;
}

static nir_def *
samples_input(nir_builder *b, unsigned slot, enum glsl_interp_mode how, bool centroid, bool sample)
{
	nir_variable *in = test_in(b, slot, glsl_vec4_type(), how);

	in->data.centroid = centroid;
	in->data.sample = sample;
	return nir_load_var(b, in);
}

/* a value of the triangle so far from the middle of a pixel */
static void
samples_near(uint32_t got, const float value[3], bool smooth, unsigned pixel, const float beside[2], const char *what)
{
	const double x = pixel % WIDTH + 0.5 + (double)beside[0], y = pixel / WIDTH + 0.5 + (double)beside[1];
	const double b1 = x / (double)TEST_SIDE, b2 = y / (double)TEST_SIDE;
	const double part[3] = { (1.0 - b1 - b2) / (double)triangle.w[0], b1 / (double)triangle.w[1], b2 / (double)triangle.w[2] };
	double want = test_linear(value, x, y);

	if (smooth) {
		want = ((double)value[0] * part[0] + (double)value[1] * part[1] + (double)value[2] * part[2]) / (part[0] + part[1] + part[2]);
	}
	test_near(got, want, 1e-5, what);
}

/* `each`: an input wanted where the sample is, which is enough for a run of its own; else the shader does not ask */
static void
samples_places(bool each)
{
	static const float middle[2] = { 0, 0 };
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "samples: places");
	struct run_area area;
	const struct pvr_fragment_state state = samples_state(&area);
	nir_def *plain = samples_input(&b, VAR(0), INTERP_MODE_SMOOTH, false, false), *inside = samples_input(&b, VAR(1), INTERP_MODE_SMOOTH, true, false);

	test_give(&b, FRAG_RESULT_DATA0, plain, GLSL_TYPE_UINT);
	test_give(&b, FRAG_RESULT_DATA1, inside, GLSL_TYPE_UINT);
	test_give(&b, FRAG_RESULT_DATA2, samples_input(&b, VAR(2), INTERP_MODE_NOPERSPECTIVE, !each, each), GLSL_TYPE_UINT);
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	test_check(run.program.fragment.each_sample == each, "samples: once for each", run.program.fragment.each_sample, each);
	for (unsigned i = 0; i < PIXELS * SAMPLES; i++) {
		const uint32_t *got = storage + i * area.pixel_words;
		float sample[2], centroid[2];

		run_sample_place(i % SAMPLES, sample);
		run_sample_place(~0u, centroid);
		for (unsigned k = 0; k < 4; k++) {
			samples_near(got[k], triangle.value[VAR(0)][k], true, i / SAMPLES, middle, "samples: the middle");
			samples_near(got[4 + k], triangle.value[VAR(1)][k], true, i / SAMPLES, centroid, "samples: what is covered");
			samples_near(got[8 + k], triangle.value[VAR(2)][k], false, i / SAMPLES, each ? sample : centroid, "samples: where it is");
		}
	}
}

/* a pixel of one sample: every place is its middle, and it runs once whatever is asked */
static void
samples_one(void)
{
	static const float middle[2] = { 0, 0 };
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "samples: one");
	struct run_area area;
	struct pvr_fragment_state state = samples_state(&area);

	state.samples_log2 = 0;
	area.samples = 0;
	test_give(&b, FRAG_RESULT_DATA0, samples_input(&b, VAR(0), INTERP_MODE_SMOOTH, true, false), GLSL_TYPE_UINT);
	test_give(&b, FRAG_RESULT_DATA1, samples_input(&b, VAR(1), INTERP_MODE_SMOOTH, false, true), GLSL_TYPE_UINT);
	test_give(&b, FRAG_RESULT_DATA2, nir_pad_vec4(&b, nir_iadd_imm(&b, nir_load_sample_id(&b), 7)), GLSL_TYPE_UINT);
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	test_check(!run.program.fragment.each_sample, "samples: one needs no runs of its own", 1, 0);
	for (unsigned i = 0; i < PIXELS; i++) {
		const uint32_t *got = storage + i * area.pixel_words;

		samples_near(got[0], triangle.value[VAR(0)][0], true, i, middle, "samples: one, what is covered");
		samples_near(got[4], triangle.value[VAR(1)][0], true, i, middle, "samples: one, where it is");
		test_check(got[8] == 7, "samples: one, its number", got[8], 7);
	}
}

static void
samples_number(void)
{
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "samples: number");
	struct run_area area;
	const struct pvr_fragment_state state = samples_state(&area);

	test_give(&b, FRAG_RESULT_DATA0, nir_vec4(&b, nir_load_sample_id(&b), nir_imm_int(&b, 1), nir_imm_int(&b, 2), nir_imm_int(&b, 3)), GLSL_TYPE_UINT);
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	test_check(run.program.fragment.each_sample, "samples: a number of its own", 0, 1);
	for (unsigned i = 0; i < PIXELS * SAMPLES; i++) {
		test_check(storage[i * area.pixel_words] == i % SAMPLES, "samples: its number", storage[i * area.pixel_words], i % SAMPLES);
	}
}

/* -- refused -- */

enum samples_asks { ASKS_PLACE, ASKS_COVERED, ASKS_COVERED_EACH, ASKS_AT, ASKS };

static nir_def *
samples_asked(nir_builder *b, enum samples_asks what)
{
	switch (what) {
	case ASKS_PLACE: return nir_pad_vec4(b, nir_load_sample_pos(b));
	case ASKS_AT:
		return nir_load_interpolated_input(b, 4, 32, nir_load_barycentric_at_sample(b, 32, nir_imm_int(b, 1), .interp_mode = INTERP_MODE_SMOOTH),
		    nir_imm_int(b, 0), .dest_type = nir_type_float32, .io_semantics = { .location = VAR(0), .num_slots = 1 });
	default: return nir_pad_vec4(b, nir_load_sample_mask_in(b));
	}
}

static void
samples_refused(void)
{
	static const char *const why[ASKS] = { "where in its pixel a sample is", NULL, "the samples a triangle covers, asked for once for each sample",
		"an input that is chosen at run time, or worked out at a place that is not known" };

	for (unsigned what = 0; what < ASKS; what++) {
		nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "samples: refused");
		struct pvr_program program;
		struct run_area area;
		const struct pvr_fragment_state state = samples_state(&area);
		bool good;

		test_give(&b, FRAG_RESULT_DATA0, samples_asked(&b, (enum samples_asks)what), GLSL_TYPE_UINT);
		if (what == ASKS_COVERED_EACH) {
			test_give(&b, FRAG_RESULT_DATA1, nir_pad_vec4(&b, nir_load_sample_id(&b)), GLSL_TYPE_UINT);
		}
		good = pvr_nir_compile_fragment(b.shader, &state, &program);
		test_check(good == (why[what] == NULL), "samples: refused", good, what);
		test_check(why[what] == NULL || (program.wrong != NULL && strcmp(program.wrong, why[what]) == 0), "samples: why", what, 0);
		pvr_program_end(&program);
		ralloc_free(b.shader);
	}
}

void
test_samples(void)
{
	samples_places(true);
	samples_places(false);
	samples_one();
	samples_number();
	samples_refused();
}
