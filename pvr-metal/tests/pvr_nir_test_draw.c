/* SPDX-License-Identifier: MIT-0 */
#include "pvr_nir_test_draw.h"

#include "util/format/u_format.h"
#include "util/half_float.h"

/* -- shaders -- */

nir_builder
test_stage(mesa_shader_stage stage, const char *name)
{
	nir_builder b = nir_builder_init_simple_shader(stage, &pvr_nir_options, "%s", name);

	b.fp_math_ctrl = nir_fp_no_fast_math;
	return b;
}

nir_variable *
test_in(nir_builder *b, unsigned slot, const struct glsl_type *type, enum glsl_interp_mode interp)
{
	nir_variable *var = nir_variable_create(b->shader, nir_var_shader_in, type, NULL);

	var->data.location = (int)slot;
	var->data.interpolation = interp;
	return var;
}

nir_variable *
test_out(nir_builder *b, unsigned slot, const struct glsl_type *type)
{
	nir_variable *var = nir_variable_create(b->shader, nir_var_shader_out, type, NULL);

	var->data.location = (int)slot;
	return var;
}

void
test_give(nir_builder *b, unsigned slot, nir_def *value, enum glsl_base_type type)
{
	nir_store_var(b, test_out(b, slot, glsl_vector_type(type, value->num_components)), value, nir_component_mask(value->num_components));
}

static bool
test_shows(const nir_builder *b)
{
	return getenv("PVR_SHOW") != NULL && strcmp(getenv("PVR_SHOW"), b->shader->info.name) == 0;
}

static void
test_before(const nir_builder *b)
{
	nir_validate_shader(b->shader, "as the test built it");
	if (test_shows(b)) {
		nir_print_shader(b->shader, stderr);
	}
}

static void
test_behind(const nir_builder *b, const struct run *run)
{
	if (test_shows(b)) {
		nir_print_shader(b->shader, stderr);
		run_print(&run->program);
	}
}

/* the words are done with; what the program said of itself is not */
static bool
test_done(nir_builder *b, struct run *run, bool good)
{
	struct pvr_program about = run->program;

	if (!good) {
		fprintf(stderr, "%s: %s\n", b->shader->info.name, run->wrong);
	}
	test_check(good, "it runs", good, true);
	pvr_program_end(&run->program);
	about.words = NULL;
	about.shared = NULL;
	about.tables = NULL;
	run->program = about;
	ralloc_free(b->shader);
	return good;
}

bool
test_vertices(nir_builder *b, const struct pvr_vertex_state *state, struct run *run, const uint32_t first_count[4], uint32_t *results)
{
	bool good;

	test_before(b);
	good = pvr_nir_compile_vertex(b->shader, state, &run->program);
	test_behind(b, run);
	run->wrong = run->program.wrong;
	good = good && run_vertices(run, first_count[0], first_count[1], first_count[2], first_count[3], results);
	return test_done(b, run, good);
}

/* -- a triangle -- */

float
test_float(float least, float most)
{
	return least + (most - least) * (float)(test_random() & 0xffffffu) / 16777215.0f;
}

void
test_triangle(struct test_triangle *t)
{
	for (unsigned v = 0; v < 3; v++) {
		t->w[v] = test_float(0.5f, 4.0f);
		t->z[v] = test_float(0.0f, 1.0f);
		for (unsigned slot = 0; slot < NUM_TOTAL_VARYING_SLOTS; slot++) {
			for (unsigned i = 0; i < 4; i++) {
				t->value[slot][i][v] = test_float(-8.0f, 8.0f);
			}
		}
	}
	t->number = test_random();
}

double
test_linear(const float value[3], double x, double y)
{
	double b1 = x / (double)TEST_SIDE, b2 = y / (double)TEST_SIDE;

	return (double)value[0] * (1.0 - b1 - b2) + (double)value[1] * b1 + (double)value[2] * b2;
}

double
test_smooth(const struct test_triangle *t, const float value[3], unsigned x, unsigned y)
{
	double b1 = ((double)x + 0.5) / (double)TEST_SIDE, b2 = ((double)y + 0.5) / (double)TEST_SIDE;
	double part[3] = { (1.0 - b1 - b2) / (double)t->w[0], b1 / (double)t->w[1], b2 / (double)t->w[2] };

	return ((double)value[0] * part[0] + (double)value[1] * part[1] + (double)value[2] * part[2]) / (part[0] + part[1] + part[2]);
}

static void
test_plane(uint32_t plane[3], float a, float b, float c)
{
	plane[PVR_PLANE_X] = fui((b - a) / TEST_SIDE);
	plane[PVR_PLANE_Y] = fui((c - a) / TEST_SIDE);
	plane[PVR_PLANE_AT] = fui(a);
}

/* what the core's own programs work out of the vertices for a fragment shader */
static void
test_coefficients(const struct pvr_fragment_program *program, const struct test_triangle *t, uint32_t (*out)[3])
{
	for (unsigned i = 0; i < program->n_inputs; i++) {
		const struct pvr_input *in = &program->input[i];

		for (unsigned k = 0; k < in->parts; k++) {
			const float *v = t->value[in->slot][k];
			uint32_t *plane = out[in->at + k];

			switch (in->kind) {
			case PVR_INPUT_OVER_W: test_plane(plane, 1.0f / t->w[0], 1.0f / t->w[1], 1.0f / t->w[2]); break;
			case PVR_INPUT_SMOOTH: test_plane(plane, v[0] / t->w[0], v[1] / t->w[1], v[2] / t->w[2]); break;
			case PVR_INPUT_POINT:
			case PVR_INPUT_LINEAR: test_plane(plane, v[0], v[1], v[2]); break;
			case PVR_INPUT_FLAT: plane[PVR_PLANE_AT] = fui(v[0]); break;
			case PVR_INPUT_PRIMITIVE: plane[PVR_PLANE_X] = t->number; break;
			case PVR_INPUT_DEPTH: test_plane(plane, t->z[0], t->z[1], t->z[2]); break;
			}
		}
	}
}

bool
test_fragments(nir_builder *b, const struct pvr_fragment_state *state, struct run *run, const struct test_triangle *triangle, struct run_area *area)
{
	uint32_t coefficient[128][3];
	bool good;

	memset(coefficient, 0x7f, sizeof(coefficient));         /* what nobody should look at */
	test_before(b);
	good = pvr_nir_compile_fragment(b->shader, state, &run->program);
	test_behind(b, run);
	run->wrong = run->program.wrong;
	if (good) {
		test_coefficients(&run->program.fragment, triangle, coefficient);
		area->coefficient = coefficient;
		good = run_fragments(run, area);
		area->coefficient = NULL;
	}
	return test_done(b, run, good);
}

/* -- targets -- */

unsigned
test_target(struct pvr_fragment_state *state, unsigned rt, enum pipe_format format)
{
	const nir_lower_blend_channel over = { PIPE_BLEND_ADD, PIPE_BLENDFACTOR_ONE, PIPE_BLENDFACTOR_ZERO };
	unsigned at = 0;

	for (unsigned i = 0; i < PVR_TARGETS_MOST; i++) {
		unsigned words = i != rt ? pvr_storage_words(state->target[i].blend.format) : 0;

		at = words != 0 ? MAX2(at, state->target[i].at + words) : at;
	}
	state->target[rt] = (struct pvr_target){ .blend = { .format = format, .rgb = over, .alpha = over, .colormask = 0xf }, .at = (uint8_t)at };
	return at + pvr_storage_words(format);
}

/* bits of a component where the storage is not as the image: 8, 16, or 0 where it is */
static unsigned
test_storage_bits(enum pipe_format format)
{
	switch (format) {
	case PIPE_FORMAT_A8_UNORM:
	case PIPE_FORMAT_R8_UNORM:
	case PIPE_FORMAT_R8G8_UNORM:
	case PIPE_FORMAT_R8G8B8A8_UNORM:
	case PIPE_FORMAT_B8G8R8A8_UNORM:
	case PIPE_FORMAT_B5G6R5_UNORM:
	case PIPE_FORMAT_A1B5G5R5_UNORM:
	case PIPE_FORMAT_A4B4G4R4_UNORM: return 8;
	case PIPE_FORMAT_A16_FLOAT:
	case PIPE_FORMAT_R16_FLOAT:
	case PIPE_FORMAT_R16G16_FLOAT:
	case PIPE_FORMAT_R16G16B16A16_FLOAT:
	case PIPE_FORMAT_R8_SRGB:
	case PIPE_FORMAT_R8G8_SRGB:
	case PIPE_FORMAT_R8G8B8A8_SRGB:
	case PIPE_FORMAT_B8G8R8A8_SRGB:
	case PIPE_FORMAT_R10G10B10A2_UNORM:
	case PIPE_FORMAT_B10G10R10A2_UNORM:
	case PIPE_FORMAT_R11G11B10_FLOAT: return 16;
	default: return 0;
	}
}

bool
test_storage_has(enum pipe_format format, unsigned i)
{
	return i == 3 ? util_format_has_alpha(format) : !util_format_is_alpha(format) && i < util_format_get_nr_components(format);
}

void
test_storage_get(enum pipe_format format, const uint32_t *words, float color[4])
{
	unsigned bits = test_storage_bits(format);

	if (bits == 0) {
		util_format_unpack_rgba(format, color, words, 1);
		return;
	}
	for (unsigned i = 0; i < 4; i++) {
		unsigned at = util_format_is_alpha(format) ? 0 : i;

		if (!test_storage_has(format, i)) {
			color[i] = i == 3 ? 1.0f : 0.0f;
		} else if (bits == 8) {
			color[i] = (float)((const uint8_t *)words)[at] / 255.0f;
		} else {
			color[i] = _mesa_half_to_float(((const uint16_t *)words)[at]);
		}
	}
}

void
test_storage_put(enum pipe_format format, uint32_t *words, const float color[4])
{
	unsigned bits = test_storage_bits(format), parts = util_format_get_nr_components(format);

	memset(words, 0, pvr_storage_words(format) * 4u);
	if (bits == 0) {
		util_format_pack_rgba(format, words, color, 1);
		return;
	}
	for (unsigned i = 0; i < 4; i++) {
		unsigned at = util_format_is_alpha(format) ? 0 : i;

		if (test_storage_has(format, i) && bits == 8) {
			((uint8_t *)words)[at] = (uint8_t)lroundf(CLAMP(color[i], 0.0f, 1.0f) * 255.0f);
		} else if (test_storage_has(format, i)) {
			((uint16_t *)words)[at] = _mesa_float_to_half(color[i]);
		} else if (bits == 16 && parts > 2 && i == 3) {
			((uint16_t *)words)[3] = _mesa_float_to_half(1.0f);
		}
	}
}

void
test_near(uint32_t got, double want, double off, const char *what)
{
	double is = (double)uif(got);

	test_check(fabs(is - want) <= off || (isnan(is) && isnan(want)) || is == want, what, got, fui((float)want));
}
