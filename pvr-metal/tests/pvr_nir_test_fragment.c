/* SPDX-License-Identifier: MIT-0 */
/* Fragment shaders: what they get from a triangle, slopes, levels of textures, and fragments that say what becomes of them. */
#include "pvr_nir_test_draw.h"
#include "pvr_nir_test_textures.h"

#define WIDTH   24u
#define HEIGHT  14u
#define PIXELS  (WIDTH * HEIGHT)
#define VAR(n)  (VARYING_SLOT_VAR0 + (n))

static struct run run;
static struct test_triangle triangle;
static uint32_t storage[PIXELS * 32u];
static struct run_fragment said[PIXELS];
static bool covered[PIXELS];

/* targets that take a colour bit by bit, in a storage full of `there` */
static struct pvr_fragment_state
fragment_raw(unsigned targets, struct run_area *area, uint32_t there)
{
	struct pvr_fragment_state state = { 0 };

	*area = (struct run_area){ .width = WIDTH, .height = HEIGHT, .pixel = storage, .said = said };
	for (unsigned i = 0; i < targets; i++) {
		area->pixel_words = test_target(&state, i, PIPE_FORMAT_R32G32B32A32_UINT);
	}
	for (unsigned i = 0; i < ARRAY_SIZE(storage); i++) {
		storage[i] = there;
	}
	test_triangle(&triangle);
	return state;
}

static uint32_t
fragment_word(const struct run_area *area, unsigned i, unsigned rt, unsigned part)
{
	return area->pixel[i * area->pixel_words + 4u * rt + part];
}

static void
fragment_give(nir_builder *b, unsigned rt, nir_def *value)
{
	test_give(b, FRAG_RESULT_DATA0 + rt, nir_pad_vec4(b, value), GLSL_TYPE_UINT);
}

/* -- inputs -- */

static void
fragment_inputs(void)
{
	static const uint8_t slots[4] = { VAR(0), VAR(3), VAR(4), VAR(7) };
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "fragment: inputs");
	struct run_area area;
	const struct pvr_fragment_state state = fragment_raw(5, &area, 0);
	nir_variable *smooth = test_in(&b, slots[0], glsl_vec4_type(), INTERP_MODE_SMOOTH);
	nir_variable *linear = test_in(&b, slots[1], glsl_vec_type(3), INTERP_MODE_NOPERSPECTIVE);
	nir_variable *flat = test_in(&b, slots[2], glsl_vector_type(GLSL_TYPE_UINT, 4), INTERP_MODE_FLAT);
	nir_variable *half = test_in(&b, slots[3], glsl_vector_type(GLSL_TYPE_FLOAT16, 2), INTERP_MODE_SMOOTH);
	nir_variable *last = test_in(&b, slots[2], glsl_uint_type(), INTERP_MODE_FLAT), *third = test_in(&b, slots[0], glsl_float_type(), INTERP_MODE_SMOOTH);
	nir_def *z = nir_channel(&b, nir_load_var(&b, linear), 2);

	last->data.location_frac = 3;
	third->data.location_frac = 2;
	fragment_give(&b, 0, nir_load_var(&b, smooth));
	fragment_give(&b, 1, nir_vec4(&b, z, nir_channel(&b, nir_load_var(&b, linear), 0), nir_load_var(&b, last), nir_load_var(&b, third)));
	fragment_give(&b, 2, nir_load_var(&b, flat));
	fragment_give(&b, 3, nir_f2f32(&b, nir_load_var(&b, half)));
	fragment_give(&b, 4, nir_load_frag_coord(&b));
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		unsigned x = i % WIDTH, y = i / WIDTH;
		double over = test_linear((const float[3]){ 1.0f / triangle.w[0], 1.0f / triangle.w[1], 1.0f / triangle.w[2] }, x + 0.5, y + 0.5);

		for (unsigned k = 0; k < 4; k++) {
			test_near(fragment_word(&area, i, 0, k), test_smooth(&triangle, triangle.value[slots[0]][k], x, y), 1e-5, "fragment: smooth");
			test_check(fragment_word(&area, i, 2, k) == fui(triangle.value[slots[2]][k][0]), "fragment: flat", fragment_word(&area, i, 2, k),
			    fui(triangle.value[slots[2]][k][0]));
		}
		test_near(fragment_word(&area, i, 1, 0), test_linear(triangle.value[slots[1]][2], x + 0.5, y + 0.5), 1e-5, "fragment: linear");
		test_near(fragment_word(&area, i, 1, 1), test_linear(triangle.value[slots[1]][0], x + 0.5, y + 0.5), 1e-5, "fragment: linear");
		test_check(fragment_word(&area, i, 1, 2) == fui(triangle.value[slots[2]][3][0]), "fragment: the last of four", fragment_word(&area, i, 1, 2),
		    fui(triangle.value[slots[2]][3][0]));
		test_near(fragment_word(&area, i, 1, 3), test_smooth(&triangle, triangle.value[slots[0]][2], x, y), 1e-5, "fragment: the third of four");
		test_near(fragment_word(&area, i, 3, 1), test_smooth(&triangle, triangle.value[slots[3]][1], x, y), 5e-3, "fragment: a half");
		test_near(fragment_word(&area, i, 4, 0), x + 0.5, 0, "fragment: x");
		test_near(fragment_word(&area, i, 4, 1), y + 0.5, 0, "fragment: y");
		test_near(fragment_word(&area, i, 4, 2), test_linear(triangle.z, x + 0.5, y + 0.5), 1e-6, "fragment: z");
		test_near(fragment_word(&area, i, 4, 3), over, 1e-6, "fragment: one over w");
	}
	test_check(run.program.fragment.targets == 0x1f, "fragment: its targets", run.program.fragment.targets, 0x1f);
	test_check(!run.program.fragment.gives_result, "fragment: nothing to say", 1, 0);
}

/* an input worked out at a place the shader counts out from the middle of the pixel */
static void
fragment_beside(void)
{
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "fragment: inputs beside the middle");
	struct run_area area;
	const struct pvr_fragment_state state = fragment_raw(2, &area, 0);
	nir_variable *smooth = test_in(&b, VAR(2), glsl_vec4_type(), INTERP_MODE_SMOOTH), *linear = test_in(&b, VAR(5), glsl_vec4_type(), INTERP_MODE_NOPERSPECTIVE);
	nir_def *at = nir_f2u32(&b, nir_load_frag_coord(&b)), *apart;
	float *places = (float *)run.buffer[1];

	at = nir_iadd(&b, nir_imul_imm(&b, nir_channel(&b, at, 1), WIDTH), nir_channel(&b, at, 0));
	apart = test_load(&b, 2, 32, 1, nir_imul_imm(&b, at, 8));
	fragment_give(&b, 0, nir_interp_deref_at_offset(&b, 4, 32, &nir_build_deref_var(&b, smooth)->def, apart));
	fragment_give(&b, 1, nir_interp_deref_at_offset(&b, 4, 32, &nir_build_deref_var(&b, linear)->def, apart));
	for (unsigned i = 0; i < 2 * PIXELS; i++) {
		places[i] = (float)(test_random() % 16) / 16.0f - 0.5f;
	}
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		double x = i % WIDTH + 0.5 + (double)places[2 * i], y = i / WIDTH + 0.5 + (double)places[2 * i + 1];
		double over = test_linear((const float[3]){ 1.0f / triangle.w[0], 1.0f / triangle.w[1], 1.0f / triangle.w[2] }, x, y);

		for (unsigned k = 0; k < 4; k++) {
			const float *v = triangle.value[VAR(2)][k];
			double want = test_linear((const float[3]){ v[0] / triangle.w[0], v[1] / triangle.w[1], v[2] / triangle.w[2] }, x, y) / over;

			test_near(fragment_word(&area, i, 0, k), want, 1e-5, "fragment: smooth, beside the middle");
			test_near(fragment_word(&area, i, 1, k), test_linear(triangle.value[VAR(5)][k], x, y), 1e-5, "fragment: linear, beside the middle");
		}
	}
}

/* what the core knows of them: both sides, some of the pixels, a layer */
static void
fragment_known(bool back)
{
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "fragment: known");
	struct run_area area;
	const struct pvr_fragment_state state = fragment_raw(2, &area, 77);
	nir_variable *layer = test_in(&b, VARYING_SLOT_LAYER, glsl_uint_type(), INTERP_MODE_FLAT);

	for (unsigned i = 0; i < PIXELS; i++) {
		covered[i] = i % WIDTH + 2 * (i / WIDTH) < 29;
	}
	area.covered = covered;
	area.back = back;
	area.layer = 9;
	fragment_give(&b, 0, nir_vec4(&b, nir_b2i32(&b, nir_load_front_face(&b, 1)), nir_load_primitive_id(&b), nir_load_var(&b, layer), nir_load_sample_mask_in(&b)));
	fragment_give(&b, 1, nir_vec4(&b, nir_b2i32(&b, nir_load_helper_invocation(&b, 1)), nir_load_sample_id(&b),
	    nir_channel(&b, nir_load_sample_pos(&b), 1), nir_channel(&b, nir_load_point_coord(&b), 1)));
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		const uint32_t want[7] = { !back, triangle.number, 9, 1, 0, 0, fui(0.5f) };

		for (unsigned k = 0; k < 7; k++) {
			uint32_t got = storage[i * area.pixel_words + k], is = covered[i] ? want[k] : 77;

			test_check(got == is, "fragment: known to the core", got, is);
		}
		if (covered[i]) {
			test_near(storage[i * area.pixel_words + 7], test_linear(triangle.value[VARYING_SLOT_PNTC][1], i % WIDTH + 0.5, i / WIDTH + 0.5), 1e-5,
			    "fragment: where in a point");
		}
	}
}

/* -- slopes -- */

/* x * x + 3 x y and the like, to the right and down in its quad */
static void
fragment_slopes(void)
{
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "fragment: slopes");
	struct run_area area;
	const struct pvr_fragment_state state = fragment_raw(2, &area, 0);
	nir_def *at = nir_load_frag_coord(&b), *x = nir_channel(&b, at, 0), *y = nir_channel(&b, at, 1);
	nir_def *f = nir_fadd(&b, nir_fmul(&b, x, x), nir_fmul_imm(&b, nir_fmul(&b, x, y), 3.0)), *g = nir_fmul(&b, y, y);
	nir_def *half = nir_f2f16(&b, f), *sum = nir_fadd(&b, half, half);

	fragment_give(&b, 0, nir_vec4(&b, nir_ddx(&b, f), nir_ddy(&b, f), nir_ddx_fine(&b, g), nir_ddy_coarse(&b, g)));
	fragment_give(&b, 1, nir_f2f32(&b, nir_vec4(&b, nir_ddx(&b, half), nir_ddy(&b, half), nir_ddx(&b, sum), nir_ddy(&b, sum))));
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		unsigned px = i % WIDTH, py = i / WIDTH;
		double ax = px + 0.5, ay = py + 0.5, x0 = (px & ~1u) + 0.5, y0 = (py & ~1u) + 0.5;
		const double want[4] = { 2 * x0 + 1 + 3 * ay, 3 * ax, 0, 2 * y0 + 1 };

		for (unsigned k = 0; k < 4; k++) {
			test_near(fragment_word(&area, i, 0, k), want[k], 0, "fragment: a slope");
		}
		/* rounded after it was a slope, where that can be; the sum itself is one of halves */
		for (unsigned k = 0; k < 2; k++) {
			test_near(fragment_word(&area, i, 1, k), want[k], 0, "fragment: the slope of what was made a half");
			test_near(fragment_word(&area, i, 1, 2 + k), 2 * want[k], 2.0, "fragment: a half's slope");
		}
	}
}

/* -- levels of a texture -- */

enum fragment_level { LEVEL_OWN, LEVEL_BIAS, LEVEL_LEAST, LEVEL_GIVEN, LEVEL_CHOSEN, LEVELS };

static nir_def *
fragment_texture(nir_builder *b, nir_def *at, enum fragment_level how)
{
	static const nir_texop ops[LEVELS] = { nir_texop_tex, nir_texop_txb, nir_texop_tex, nir_texop_txl, nir_texop_tex };
	static const nir_tex_src_type says[LEVELS] = { [LEVEL_BIAS] = nir_tex_src_bias, [LEVEL_LEAST] = nir_tex_src_min_lod, [LEVEL_GIVEN] = nir_tex_src_lod,
	    [LEVEL_CHOSEN] = nir_tex_src_texture_offset };
	nir_tex_instr *tex = test_tex(b, ops[how], GLSL_SAMPLER_DIM_2D, false, nir_type_float32, how == LEVEL_OWN ? 1 : 2);

	test_tex_src(tex, nir_tex_src_coord, at);
	if (how == LEVEL_CHOSEN) {
		/* image 1 for the even columns, 2 for the others: no quad has one texture */
		b->shader->info.num_textures = 3;
		tex->texture_index = 1;
		test_tex_src(tex, says[how], nir_iand_imm(b, nir_f2i32(b, nir_channel(b, nir_load_frag_coord(b), 0)), 1));
	} else if (how != LEVEL_OWN) {
		test_tex_src(tex, says[how], nir_imm_float(b, how == LEVEL_BIAS ? 1.0f : 3.0f));
	}
	return test_tex_put(b, tex);
}

/* image `n`, of four levels, a texel of each saying which, and ten more for every image before */
static void
fragment_levels(unsigned n)
{
	test_image(&run, n, GLSL_SAMPLER_DIM_2D, false, PVR_PIXEL_RGBA32_FLOAT, 4);
	run.sampler[0] = test_sampler(false);
	for (unsigned level = 0; level < 4; level++) {
		for (unsigned i = 0; i < (32u >> level) * (16u >> level); i++) {
			const float texel[4] = { (float)(level + 10u * n), 0.0f, 0.0f, 0.0f };

			memcpy(test_texel(&run, n, level, i % (32u >> level), i / (32u >> level), 0, 0), texel, sizeof(texel));
		}
	}
}

/* `apart` texels between two pixels; a texel says what level it is of */
static void
fragment_level(enum fragment_level how, unsigned apart)
{
	static const char *const names[LEVELS] = { "fragment: its own level", "fragment: a bias", "fragment: a least level", "fragment: a level given",
	    "fragment: the level of a texture that is chosen" };
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, names[how]);
	struct run_area area;
	const struct pvr_fragment_state state = fragment_raw(1, &area, 0);
	unsigned level = util_logbase2(apart), want = how == LEVEL_BIAS ? level + 1 : how == LEVEL_LEAST ? MAX2(level, 3) : how == LEVEL_GIVEN ? 3 : level;
	nir_def *at = nir_trim_vector(&b, nir_load_frag_coord(&b), 2);

	for (unsigned n = 0; n < 3; n++) {
		fragment_levels(n);
	}
	fragment_give(&b, 0, fragment_texture(&b, nir_fmul(&b, at, nir_imm_vec2(&b, (float)apart / 32.0f, (float)apart / 16.0f)), how));
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	for (unsigned i = 0; i < PIXELS; i++) {
		test_near(fragment_word(&area, i, 0, 0), want + (how == LEVEL_CHOSEN ? 10u + 10u * (i % WIDTH % 2u) : 0u), 0, names[how]);
	}
}

/* -- what becomes of them -- */

/* those of odd columns in the lower half go, and one column: nobody of those stores anything behind it */
static nir_def *
fragment_gone(nir_builder *b, bool stop)
{
	nir_def *at = nir_f2u32(b, nir_load_frag_coord(b)), *x = nir_channel(b, at, 0), *y = nir_channel(b, at, 1);

	nir_push_if(b, nir_uge_imm(b, y, HEIGHT / 2u));
	{
		if (stop) {
			nir_terminate_if(b, nir_i2b(b, nir_iand_imm(b, x, 1)));
		} else {
			nir_demote_if(b, nir_i2b(b, nir_iand_imm(b, x, 1)));
		}
	}
	nir_pop_if(b, NULL);
	if (stop) {
		nir_push_if(b, nir_ieq_imm(b, x, 6));
		nir_demote(b);
		nir_pop_if(b, NULL);
	} else {
		nir_demote_if(b, nir_ieq_imm(b, x, 6));
	}
	return nir_iadd(b, nir_imul_imm(b, y, WIDTH), x);
}

static bool
fragment_is_gone(unsigned i)
{
	return (i / WIDTH >= HEIGHT / 2u && i % 2u != 0) || i % WIDTH == 6;
}

enum { KILL_PLAIN, KILL_STORES, KILL_EARLY, KILL_DEPTH, KILL_SAMPLES, KILL_ALL, KILLS };

static void
fragment_kill_build(nir_builder *b, unsigned how, bool stop)
{
	nir_def *number = fragment_gone(b, stop), *before = nir_imm_int(b, 0);

	if (how == KILL_STORES || how == KILL_EARLY || how == KILL_ALL) {
		b->shader->info.fs.early_fragment_tests = how == KILL_EARLY;
		test_store(b, nir_iadd_imm(b, number, 1), 0, nir_imul_imm(b, number, 4));
		before = nir_ssbo_atomic(b, 32, nir_imm_int(b, 1), nir_imm_int(b, 0), nir_imm_int(b, 1), .atomic_op = nir_atomic_op_iadd);
	}
	if (how == KILL_DEPTH || how == KILL_ALL) {
		test_give(b, FRAG_RESULT_DEPTH, nir_fmul_imm(b, nir_u2f32(b, number), 1.0 / PIXELS), GLSL_TYPE_FLOAT);
	}
	if (how == KILL_SAMPLES || how == KILL_ALL) {
		test_give(b, FRAG_RESULT_SAMPLE_MASK, nir_iand_imm(b, number, 1), GLSL_TYPE_UINT);
	}
	/* a helper is one the core brought along or one that is gone */
	fragment_give(b, 0, nir_vec4(b, number, nir_b2i32(b, nir_is_helper_invocation(b, 1)), nir_ddx(b, nir_u2f32(b, number)), before));
}

static void
fragment_kill(unsigned how, bool stop)
{
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, "fragment: given up");
	struct run_area area;
	const struct pvr_fragment_state state = fragment_raw(1, &area, 5);
	bool stores = how == KILL_STORES || how == KILL_EARLY || how == KILL_ALL, deep = how == KILL_DEPTH || how == KILL_ALL;
	bool samples = how == KILL_SAMPLES || how == KILL_ALL;
	unsigned count = 0;

	memset(run.buffer, 0, sizeof(run.buffer));
	for (unsigned i = 0; i < PIXELS; i++) {
		covered[i] = i % 11u != 0;
	}
	area.covered = covered;
	fragment_kill_build(&b, how, stop);
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	test_check(run.program.fragment.kills && run.program.fragment.stores == stores && run.program.fragment.early == (how == KILL_EARLY),
	    "fragment: what its program says", how, how);
	for (unsigned i = 0; i < PIXELS; i++) {
		bool gone = fragment_is_gone(i), there = covered[i] && !gone;
		uint32_t in_memory = ((const uint32_t *)run.buffer[0])[i], want = stores && there ? i + 1 : 0;
		uint32_t gave = (deep || (stores && how != KILL_EARLY) ? PVR_RESULT_DEPTH : 0) | (samples ? PVR_RESULT_SAMPLES : 0);

		count += there;
		test_check(said[i].kept == !gone, "fragment: whether it is there", said[i].kept, !gone);
		test_check(said[i].gave == gave, "fragment: what it says", said[i].gave, gave);
		test_check(in_memory == want, "fragment: a store", in_memory, want);
		test_check(fragment_word(&area, i, 0, 0) == (there ? i : 5), "fragment: its colour", fragment_word(&area, i, 0, 0), there ? i : 5);
		if (there) {
			test_check(fragment_word(&area, i, 0, 1) == 0, "fragment: a helper", 1, 0);
			test_near(fragment_word(&area, i, 0, 2), 1.0, 0, "fragment: a slope beside one that is gone");
		}
		if (deep) {
			test_near(said[i].depth, (double)i / PIXELS, 1e-6, "fragment: how deep it says it is");
		} else if (gave != 0 && !samples) {
			test_near(said[i].depth, test_linear(triangle.z, i % WIDTH + 0.5, i / WIDTH + 0.5), 1e-6, "fragment: how deep it is");
		}
		test_check(!samples || said[i].samples == (i & 1), "fragment: its samples", said[i].samples, i & 1);
	}
	test_check(!stores || ((const uint32_t *)run.buffer[1])[0] == count, "fragment: all that store", ((const uint32_t *)run.buffer[1])[0], count);
}

void
test_fragment(void)
{
	fragment_inputs();
	fragment_beside();
	fragment_known(false);
	fragment_known(true);
	fragment_slopes();
	for (enum fragment_level how = LEVEL_OWN; how < LEVELS; how++) {
		fragment_level(how, 1);
		fragment_level(how, 2);
		fragment_level(how, 4);
	}
	for (unsigned how = 0; how < KILLS; how++) {
		fragment_kill(how, false);
		fragment_kill(how, true);
	}
}
