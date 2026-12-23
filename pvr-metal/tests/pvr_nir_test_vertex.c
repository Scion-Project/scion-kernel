/* SPDX-License-Identifier: MIT-0 */
/* Vertex shaders: attributes against Mesa's own reading of their formats on the CPU, numbers, and the order of results. */
#include "pvr_nir_test_draw.h"

#include "util/format/u_format.h"

#define VERTICES        37u
#define FIRST           3u
#define INSTANCES       5u
#define FIRST_INSTANCE  2u
#define ALL             (VERTICES * INSTANCES)

static struct run run;
static uint32_t results[ALL * PVR_SIM_RESULTS];
static const uint32_t draw[4] = { FIRST, VERTICES, FIRST_INSTANCE, INSTANCES };

static const uint32_t *
vertex_result(unsigned i, unsigned slot)
{
	for (unsigned k = 0; k < run.program.vertex.n_outputs; k++) {
		if (run.program.vertex.output[k].slot == slot) {
			return results + i * run.program.vertex.words + run.program.vertex.output[k].at;
		}
	}
	test_check(false, "vertex: a result nobody gave", 0, slot);
	return results;
}

/* -- attributes -- */

/* all of MTLVertexFormat */
static const enum pipe_format vertex_formats[] = {
	PIPE_FORMAT_R8_UINT, PIPE_FORMAT_R8G8_UINT, PIPE_FORMAT_R8G8B8_UINT, PIPE_FORMAT_R8G8B8A8_UINT,
	PIPE_FORMAT_R8_SINT, PIPE_FORMAT_R8G8_SINT, PIPE_FORMAT_R8G8B8_SINT, PIPE_FORMAT_R8G8B8A8_SINT,
	PIPE_FORMAT_R8_UNORM, PIPE_FORMAT_R8G8_UNORM, PIPE_FORMAT_R8G8B8_UNORM, PIPE_FORMAT_R8G8B8A8_UNORM,
	PIPE_FORMAT_R8_SNORM, PIPE_FORMAT_R8G8_SNORM, PIPE_FORMAT_R8G8B8_SNORM, PIPE_FORMAT_R8G8B8A8_SNORM,
	PIPE_FORMAT_R16_UINT, PIPE_FORMAT_R16G16_UINT, PIPE_FORMAT_R16G16B16_UINT, PIPE_FORMAT_R16G16B16A16_UINT,
	PIPE_FORMAT_R16_SINT, PIPE_FORMAT_R16G16_SINT, PIPE_FORMAT_R16G16B16_SINT, PIPE_FORMAT_R16G16B16A16_SINT,
	PIPE_FORMAT_R16_UNORM, PIPE_FORMAT_R16G16_UNORM, PIPE_FORMAT_R16G16B16_UNORM, PIPE_FORMAT_R16G16B16A16_UNORM,
	PIPE_FORMAT_R16_SNORM, PIPE_FORMAT_R16G16_SNORM, PIPE_FORMAT_R16G16B16_SNORM, PIPE_FORMAT_R16G16B16A16_SNORM,
	PIPE_FORMAT_R16_FLOAT, PIPE_FORMAT_R16G16_FLOAT, PIPE_FORMAT_R16G16B16_FLOAT, PIPE_FORMAT_R16G16B16A16_FLOAT,
	PIPE_FORMAT_R32_FLOAT, PIPE_FORMAT_R32G32_FLOAT, PIPE_FORMAT_R32G32B32_FLOAT, PIPE_FORMAT_R32G32B32A32_FLOAT,
	PIPE_FORMAT_R32_UINT, PIPE_FORMAT_R32G32_UINT, PIPE_FORMAT_R32G32B32_UINT, PIPE_FORMAT_R32G32B32A32_UINT,
	PIPE_FORMAT_R32_SINT, PIPE_FORMAT_R32G32_SINT, PIPE_FORMAT_R32G32B32_SINT, PIPE_FORMAT_R32G32B32A32_SINT,
	PIPE_FORMAT_R10G10B10A2_UNORM, PIPE_FORMAT_R10G10B10A2_SNORM, PIPE_FORMAT_B8G8R8A8_UNORM,
	PIPE_FORMAT_R11G11B10_FLOAT, PIPE_FORMAT_R9G9B9E5_FLOAT,
};

static enum glsl_base_type
vertex_type(enum pipe_format format)
{
	return util_format_is_pure_uint(format) ? GLSL_TYPE_UINT : util_format_is_pure_sint(format) ? GLSL_TYPE_INT : GLSL_TYPE_FLOAT;
}

/* any that keeps to what Metal wants of one, with every vertex inside of the buffer */
static struct pvr_attribute
vertex_attribute(enum pipe_format format)
{
	unsigned bytes = util_format_get_blocksize(format), align = bytes % 4u == 0 ? 4 : bytes % 2u == 0 ? 2 : 1;
	struct pvr_attribute a = { .format = format, .buffer = test_random() % RUN_BUFFERS, .step = test_random() % 3u, .rate = test_random() % 4u };

	a.offset = test_random() % 32u * align;
	a.stride = a.step == PVR_STEP_NONE ? 0 : ALIGN_POT(bytes, 4) + test_random() % 8u * 4u;
	return a;
}

static unsigned
vertex_index(const struct pvr_attribute *a, unsigned i)
{
	unsigned instance = i / VERTICES;

	switch (a->step) {
	case PVR_STEP_VERTEX: return FIRST + i % VERTICES;
	case PVR_STEP_INSTANCE: return FIRST_INSTANCE + instance / MAX2(a->rate, 1u);
	default: return 0;
	}
}

static void
vertex_attribute_check(const struct pvr_attribute *a, unsigned slot)
{
	for (unsigned i = 0; i < ALL; i++) {
		const uint32_t *got = vertex_result(i, slot);
		uint32_t want[4];

		util_format_unpack_rgba(a->format, want, run.buffer[a->buffer] + a->offset + vertex_index(a, i) * a->stride, 1);
		for (unsigned k = 0; k < 4; k++) {
			if (vertex_type(a->format) == GLSL_TYPE_FLOAT) {
				test_near(got[k], (double)uif(want[k]), fabs((double)uif(want[k])) * 2e-7, util_format_name(a->format));
			} else {
				test_check(got[k] == want[k], util_format_name(a->format), got[k], want[k]);
			}
		}
	}
}

static void
vertex_attributes(void)
{
	for (unsigned n = 0; n < 2 * ARRAY_SIZE(vertex_formats); n++) {
		nir_builder b = test_stage(MESA_SHADER_VERTEX, "vertex: attributes");
		struct pvr_vertex_state state = { 0 };
		unsigned at[3] = { test_random() % 5u, 5 + test_random() % 5u, 10 + test_random() % 6u };

		for (unsigned i = 0; i < sizeof(run.buffer); i++) {
			run.buffer[i / RUN_BYTES][i % RUN_BYTES] = (uint8_t)test_random();
		}
		test_give(&b, VARYING_SLOT_POS, nir_imm_vec4(&b, 0.0f, 0.0f, 0.0f, 1.0f), GLSL_TYPE_FLOAT);
		for (unsigned k = 0; k < 3; k++) {
			enum pipe_format format = vertex_formats[(n + k * 17u) % ARRAY_SIZE(vertex_formats)];
			enum glsl_base_type type = vertex_type(format);
			nir_variable *in = test_in(&b, VERT_ATTRIB_GENERIC0 + at[k], glsl_vector_type(type, 4), INTERP_MODE_NONE);

			state.attribute[at[k]] = vertex_attribute(format);
			test_give(&b, VARYING_SLOT_VAR0 + k, nir_load_var(&b, in), type);
		}
		if (test_vertices(&b, &state, &run, draw, results)) {
			for (unsigned k = 0; k < 3; k++) {
				vertex_attribute_check(&state.attribute[at[k]], VARYING_SLOT_VAR0 + k);
			}
		}
	}
}

/* part of one, and as halves */
static void
vertex_attribute_parts(void)
{
	nir_builder b = test_stage(MESA_SHADER_VERTEX, "vertex: part of an attribute");
	struct pvr_vertex_state state = { 0 };
	nir_variable *two = test_in(&b, VERT_ATTRIB_GENERIC0, glsl_vec2_type(), INTERP_MODE_NONE);
	nir_variable *last = test_in(&b, VERT_ATTRIB_GENERIC2, glsl_float_type(), INTERP_MODE_NONE);
	nir_variable *half = test_in(&b, VERT_ATTRIB_GENERIC1, glsl_vector_type(GLSL_TYPE_FLOAT16, 3), INTERP_MODE_NONE);

	for (unsigned i = 0; i < RUN_BYTES / 4u; i++) {
		((float *)run.buffer[0])[i] = (float)i * 0.25f;
	}
	state.attribute[0] = (struct pvr_attribute){ .format = PIPE_FORMAT_R32G32B32A32_FLOAT, .stride = 32, .offset = 4 };
	state.attribute[1] = (struct pvr_attribute){ .format = PIPE_FORMAT_R32G32_FLOAT, .stride = 32, .offset = 20 };
	state.attribute[2] = state.attribute[0];
	last->data.location_frac = 3;
	test_give(&b, VARYING_SLOT_POS, nir_pad_vec4(&b, nir_load_var(&b, two)), GLSL_TYPE_FLOAT);
	test_give(&b, VARYING_SLOT_VAR1, nir_load_var(&b, last), GLSL_TYPE_FLOAT);
	test_give(&b, VARYING_SLOT_VAR0, nir_fadd_imm(&b, nir_load_var(&b, half), 1.0), GLSL_TYPE_FLOAT16);
	if (!test_vertices(&b, &state, &run, draw, results)) {
		return;
	}
	for (unsigned i = 0; i < ALL; i++) {
		const uint32_t *pos = vertex_result(i, VARYING_SLOT_POS), *var = vertex_result(i, VARYING_SLOT_VAR0);
		double row = 8.0 * (FIRST + i % VERTICES);

		test_near(pos[0], (row + 1) * 0.25, 0, "vertex: x of four");
		test_near(pos[1], (row + 2) * 0.25, 0, "vertex: y of four");
		test_near(vertex_result(i, VARYING_SLOT_VAR1)[0], (row + 4) * 0.25, 0, "vertex: the last of four");
		test_near(var[0], (row + 5) * 0.25 + 1, 0, "vertex: x in a half");
		test_near(var[1], (row + 6) * 0.25 + 1, 0, "vertex: y in a half");
		test_near(var[2], 1.0, 0, "vertex: z that is not there");
	}
}

/* -- numbers -- */

static void
vertex_numbers(void)
{
	const struct pvr_vertex_state state = { 0 };
	const char *const what[4] = { "vertex: its number", "vertex: its instance", "vertex: the first one", "vertex: the first instance" };

	for (unsigned bases = 0; bases < 2; bases++) {
		nir_builder b = test_stage(MESA_SHADER_VERTEX, "vertex: numbers");
		nir_def *number = nir_load_vertex_id(&b), *instance = nir_load_instance_id(&b);

		test_give(&b, VARYING_SLOT_POS, nir_u2f32(&b, nir_vec4(&b, number, number, number, number)), GLSL_TYPE_FLOAT);
		if (bases != 0) {
			test_give(&b, VARYING_SLOT_VAR0, nir_vec4(&b, number, instance, nir_load_first_vertex(&b), nir_load_base_instance(&b)), GLSL_TYPE_UINT);
		} else {
			test_give(&b, VARYING_SLOT_VAR0, number, GLSL_TYPE_UINT);
		}
		if (!test_vertices(&b, &state, &run, draw, results)) {
			continue;
		}
		test_check(run.program.vertex.bases == (bases != 0), "vertex: whether it wants the first ones", run.program.vertex.bases, bases);
		for (unsigned i = 0; i < ALL; i++) {
			const uint32_t want[4] = { FIRST + i % VERTICES, i / VERTICES, FIRST, FIRST_INSTANCE };

			for (unsigned k = 0; k < (bases != 0 ? 4u : 1u); k++) {
				uint32_t got = vertex_result(i, VARYING_SLOT_VAR0)[k];

				test_check(got == want[k], what[k], got, want[k]);
			}
		}
	}
}

/* -- results -- */

/* stored in no order and in branches, with words that nobody stores; they come out in the one order the driver knows */
static void
vertex_order(void)
{
	static const struct pvr_output want[] = { { VARYING_SLOT_POS, 4, 0 }, { VARYING_SLOT_VAR0 + 1, 2, 4 }, { VARYING_SLOT_VAR0 + 5, 3, 6 },
		{ VARYING_SLOT_VAR0 + 9, 1, 9 }, { VARYING_SLOT_PSIZ, 1, 10 }, { VARYING_SLOT_VIEWPORT, 1, 11 }, { VARYING_SLOT_LAYER, 1, 12 },
		{ VARYING_SLOT_CLIP_DIST0, 4, 13 }, { VARYING_SLOT_CLIP_DIST1, 1, 17 } };
	const struct pvr_vertex_state state = { 0 };
	nir_builder b = test_stage(MESA_SHADER_VERTEX, "vertex: order");
	nir_def *number = nir_load_vertex_id(&b), *f = nir_u2f32(&b, number);
	nir_variable *clip = test_out(&b, VARYING_SLOT_CLIP_DIST0, glsl_array_type(glsl_float_type(), 5, 0));
	nir_variable *branch = test_out(&b, VARYING_SLOT_VAR0 + 1, glsl_vec2_type());
	nir_variable *holes = test_out(&b, VARYING_SLOT_VAR0 + 5, glsl_vec_type(3));

	clip->data.compact = true;
	b.shader->info.clip_distance_array_size = 5;
	for (unsigned i = 0; i < 5; i++) {
		nir_store_deref(&b, nir_build_deref_array_imm(&b, nir_build_deref_var(&b, clip), i), nir_fadd_imm(&b, f, 10.0 * i), 1);
	}
	test_give(&b, VARYING_SLOT_LAYER, nir_iadd_imm(&b, number, 7), GLSL_TYPE_INT);
	test_give(&b, VARYING_SLOT_VIEWPORT, nir_iadd_imm(&b, number, 8), GLSL_TYPE_INT);
	test_give(&b, VARYING_SLOT_PSIZ, nir_fadd_imm(&b, f, 0.5), GLSL_TYPE_FLOAT);
	test_give(&b, VARYING_SLOT_VAR0 + 9, nir_u2u16(&b, nir_iadd_imm(&b, number, 65530)), GLSL_TYPE_UINT16);
	nir_store_var(&b, holes, nir_vec3(&b, f, f, f), 5);
	nir_store_var(&b, branch, nir_imm_vec2(&b, 1.0f, 2.0f), 3);
	nir_push_if(&b, nir_ieq_imm(&b, nir_iand_imm(&b, number, 1), 0));
	{
		nir_store_var(&b, branch, nir_vec2(&b, f, f), 2);
	}
	nir_pop_if(&b, NULL);
	test_give(&b, VARYING_SLOT_POS, nir_vec4(&b, f, nir_fneg(&b, f), f, f), GLSL_TYPE_FLOAT);
	if (!test_vertices(&b, &state, &run, draw, results)) {
		return;
	}
	test_check(run.program.vertex.n_outputs == ARRAY_SIZE(want), "vertex: outputs", run.program.vertex.n_outputs, ARRAY_SIZE(want));
	test_check(run.program.vertex.gives_size && run.program.vertex.gives_layer && run.program.vertex.gives_viewport, "vertex: what it gives besides", 0, 1);
	test_check(run.program.vertex.clips == 0x1f, "vertex: its clip distances", run.program.vertex.clips, 0x1f);
	for (unsigned i = 0; i < ARRAY_SIZE(want); i++) {
		const struct pvr_output *got = &run.program.vertex.output[i];

		test_check(memcmp(got, &want[i], sizeof(want[i])) == 0, "vertex: an output's place", got->slot, want[i].slot);
	}
	for (unsigned i = 0; i < ALL; i++) {
		uint32_t n = FIRST + i % VERTICES;
		double v = n;

		test_near(vertex_result(i, VARYING_SLOT_POS)[1], -v, 0, "vertex: position");
		test_near(vertex_result(i, VARYING_SLOT_VAR0 + 1)[0], 1.0, 0, "vertex: before a branch");
		test_near(vertex_result(i, VARYING_SLOT_VAR0 + 1)[1], n % 2 == 0 ? v : 2.0, 0, "vertex: in a branch");
		test_near(vertex_result(i, VARYING_SLOT_VAR0 + 5)[2], v, 0, "vertex: behind a word nobody stores");
		test_check(vertex_result(i, VARYING_SLOT_VAR0 + 9)[0] == ((n + 65530) & 0xffff), "vertex: sixteen bits", vertex_result(i, VARYING_SLOT_VAR0 + 9)[0], n);
		test_near(vertex_result(i, VARYING_SLOT_PSIZ)[0], v + 0.5, 0, "vertex: a point's size");
		test_check(vertex_result(i, VARYING_SLOT_LAYER)[0] == n + 7, "vertex: layer", vertex_result(i, VARYING_SLOT_LAYER)[0], n + 7);
		test_check(vertex_result(i, VARYING_SLOT_VIEWPORT)[0] == n + 8, "vertex: viewport", vertex_result(i, VARYING_SLOT_VIEWPORT)[0], n + 8);
		for (unsigned k = 0; k < 5; k++) {
			test_near(vertex_result(i, k < 4 ? VARYING_SLOT_CLIP_DIST0 : VARYING_SLOT_CLIP_DIST1)[k % 4], v + 10.0 * k, 0, "vertex: a clip distance");
		}
	}
}

/* with a fragment shader behind it: the words that one reads and no others, by how they are worked out */
static void
vertex_linked(void)
{
	static const struct pvr_fragment_program to = { .n_inputs = 9, .input = {
		{ PVR_INPUT_OVER_W, 0, 1, 0 }, { PVR_INPUT_SMOOTH, VARYING_SLOT_VAR0 + 3, 2, 1 }, { PVR_INPUT_SMOOTH, VARYING_SLOT_VAR0 + 4, 1, 3 },
		{ PVR_INPUT_LINEAR, VARYING_SLOT_VAR0 + 1, 3, 4 }, { PVR_INPUT_FLAT, VARYING_SLOT_VAR0 + 2, 4, 7 },
		{ PVR_INPUT_FLAT, VARYING_SLOT_VAR0 + 7, 1, 11 }, { PVR_INPUT_POINT, VARYING_SLOT_PNTC, 2, 12 },
		{ PVR_INPUT_PRIMITIVE, VARYING_SLOT_PRIMITIVE_ID, 1, 14 }, { PVR_INPUT_DEPTH, 0, 1, 15 } } };
	static const struct pvr_output want[] = { { VARYING_SLOT_POS, 4, 0 }, { VARYING_SLOT_VAR0 + 3, 2, 4 }, { VARYING_SLOT_VAR0 + 4, 1, 6 },
		{ VARYING_SLOT_VAR0 + 2, 4, 7 }, { VARYING_SLOT_VAR0 + 7, 1, 11 }, { VARYING_SLOT_VAR0 + 1, 3, 12 }, { VARYING_SLOT_PSIZ, 1, 15 } };
	const struct pvr_vertex_state state = { .fragment = &to };
	nir_builder b = test_stage(MESA_SHADER_VERTEX, "vertex: linked");
	nir_def *f = nir_u2f32(&b, nir_load_vertex_id(&b));
	const struct pvr_vertex_program *v = &run.program.vertex;

	test_give(&b, VARYING_SLOT_PSIZ, f, GLSL_TYPE_FLOAT);
	for (unsigned slot = 0; slot < 7; slot++) {
		nir_def *base = nir_fadd_imm(&b, f, 100.0 * slot);

		test_give(&b, VARYING_SLOT_VAR0 + slot, nir_vec4(&b, base, nir_fadd_imm(&b, base, 0.25), nir_fadd_imm(&b, base, 0.5),
		    nir_fadd_imm(&b, base, 0.75)), GLSL_TYPE_FLOAT);
	}
	test_give(&b, VARYING_SLOT_POS, nir_vec4(&b, f, f, f, f), GLSL_TYPE_FLOAT);
	if (!test_vertices(&b, &state, &run, draw, results)) {
		return;
	}
	test_check(v->n_outputs == ARRAY_SIZE(want), "linked: outputs", v->n_outputs, ARRAY_SIZE(want));
	for (unsigned i = 0; i < ARRAY_SIZE(want); i++) {
		test_check(memcmp(&v->output[i], &want[i], sizeof(want[i])) == 0, "linked: an output's place", v->output[i].slot, want[i].slot);
	}
	test_check(v->smooth == 3 && v->flat == 5 && v->linear == 3, "linked: how many of each kind", v->smooth, 3);
	test_check(v->gives_size && !v->gives_layer && !v->gives_viewport && v->clips == 0, "linked: what follows", v->gives_size, 1);
	for (unsigned i = 0; i < ALL; i++) {
		for (unsigned k = 1; k < ARRAY_SIZE(want) - 1; k++) {
			unsigned slot = want[k].slot - VARYING_SLOT_VAR0;

			for (unsigned part = 0; part < want[k].parts; part++) {
				double is = slot == 7 ? 0.0 : (double)(FIRST + i % VERTICES) + 100.0 * slot + 0.25 * part;

				test_near(vertex_result(i, want[k].slot)[part], is, 0, "linked: a word");
			}
		}
	}
}

/* a row of outputs, and no position: then there are zeros */
static void
vertex_row(void)
{
	const struct pvr_vertex_state state = { 0 };
	nir_builder b = test_stage(MESA_SHADER_VERTEX, "vertex: a row");
	nir_variable *row = test_out(&b, VARYING_SLOT_VAR0 + 2, glsl_array_type(glsl_vec2_type(), 3, 0));
	nir_def *f = nir_u2f32(&b, nir_load_vertex_id(&b));

	for (unsigned i = 0; i < 3; i++) {
		nir_store_deref(&b, nir_build_deref_array_imm(&b, nir_build_deref_var(&b, row), i), nir_vec2(&b, f, nir_imm_float(&b, (float)i)), 3);
	}
	if (!test_vertices(&b, &state, &run, draw, results)) {
		return;
	}
	test_check(run.program.vertex.words == 10, "vertex: words of a row", run.program.vertex.words, 10);
	for (unsigned i = 0; i < ALL * 3; i++) {
		const uint32_t *got = vertex_result(i / 3, VARYING_SLOT_VAR0 + 2 + i % 3);

		test_near(got[0], FIRST + i / 3 % VERTICES, 0, "vertex: one of a row");
		test_near(got[1], i % 3, 0, "vertex: which of a row");
		test_check(vertex_result(i / 3, VARYING_SLOT_POS)[i % 3] == 0, "vertex: no position", 1, 0);
	}
}

void
test_vertex(void)
{
	vertex_row();
	vertex_attributes();
	vertex_attribute_parts();
	vertex_numbers();
	vertex_order();
	vertex_linked();
}
