/* SPDX-License-Identifier: MIT-0 */
/* Halves (compiler/nir/pvr_nir_half.c): each result is as coarse as a half, to the last bit, wherever it goes from there. */
#include "pvr_nir_test.h"

#include "util/half_float.h"

#include <math.h>

#define HALF_NUMBERS    6u
#define HALF_STEPS      12u
#define HALF_LANES      32u

static struct run run;

struct half_step {
	nir_op op;
	unsigned from[3];
	bool turned;            /* the last operand is taken away */
};

static const nir_op half_ops[] = { nir_op_fadd, nir_op_fmul, nir_op_ffma, nir_op_fmin, nir_op_fmax, nir_op_fsat, nir_op_ffloor, nir_op_ffract,
	nir_op_fabs, nir_op_fneg, nir_op_flt, nir_op_fadd, nir_op_fmul, nir_op_ffma };

static float
half_value(const struct half_step *s, const float *at)
{
	const float a = at[s->from[0]], b = at[s->from[1]], c = at[s->from[2]];
	const unsigned n = s->op == nir_op_flt ? 2 : nir_op_infos[s->op].num_inputs;
	const float last = (n == 3 ? c : n == 2 ? b : a) * (s->turned ? -1.0f : 1.0f);

	switch (s->op) {
	case nir_op_fadd: return a + last;
	case nir_op_fmul: return a * last;
	case nir_op_ffma: return fmaf(a, b, last);
	case nir_op_fmin: return fminf(a, last);
	case nir_op_fmax: return fmaxf(a, last);
	case nir_op_fsat: return fminf(fmaxf(last, 0.0f), 1.0f);
	case nir_op_ffloor: return floorf(last);
	case nir_op_ffract: return last - floorf(last);
	case nir_op_fabs: return fabsf(last);
	case nir_op_fneg: return -last;
	default: return a < last ? a : c;
	}
}

static nir_def *
half_make(nir_builder *b, const struct half_step *s, nir_def *const *at)
{
	const unsigned n = s->op == nir_op_flt ? 2 : nir_op_infos[s->op].num_inputs;
	nir_def *in[3] = { at[s->from[0]], at[s->from[1]], at[s->from[2]] };

	if (s->turned) {
		in[n - 1] = nir_fneg(b, in[n - 1]);
	}
	return s->op == nir_op_flt ? nir_bcsel(b, nir_flt(b, in[0], in[1]), in[0], at[s->from[2]]) : nir_build_alu(b, s->op, in[0], in[1], in[2], NULL);
}

/* a few steps, each from any numbers before it */
static void
half_chain(void)
{
	nir_builder b = test_shader("halves", HALF_LANES, 1, 1);
	struct half_step steps[HALF_STEPS];
	nir_def *at[HALF_NUMBERS + HALF_STEPS], *lane = nir_load_local_invocation_index(&b);

	memset(&run, 0, sizeof(run));
	run.groups[0] = run.groups[1] = run.groups[2] = 1;
	for (unsigned i = 0; i < HALF_NUMBERS * HALF_LANES; i++) {
		((uint16_t *)run.buffer[0])[i] = _mesa_float_to_half((float)(int32_t)(test_random() % 20001 - 10000) / 3001.0f);
	}
	for (unsigned i = 0; i < HALF_NUMBERS; i++) {
		at[i] = test_load(&b, 1, 16, 0, nir_imul_imm(&b, nir_iadd_imm(&b, nir_imul_imm(&b, lane, HALF_NUMBERS), i), 2));
	}
	for (unsigned i = 0; i < HALF_STEPS; i++) {
		struct half_step *s = &steps[i];

		*s = (struct half_step){ half_ops[test_random() % ARRAY_SIZE(half_ops)], { 0 }, test_random() % 3 == 0 };
		for (unsigned k = 0; k < 3; k++) {
			s->from[k] = test_random() % (HALF_NUMBERS + i);
		}
		at[HALF_NUMBERS + i] = half_make(&b, s, at);
		test_store(&b, nir_f2f32(&b, at[HALF_NUMBERS + i]), 1, nir_imul_imm(&b, nir_iadd_imm(&b, nir_imul_imm(&b, lane, HALF_STEPS), i), 4));
	}
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned l = 0; l < HALF_LANES; l++) {
		float is[HALF_NUMBERS + HALF_STEPS];

		for (unsigned i = 0; i < HALF_NUMBERS; i++) {
			is[i] = _mesa_half_to_float(((const uint16_t *)run.buffer[0])[l * HALF_NUMBERS + i]);
		}
		for (unsigned i = 0; i < HALF_STEPS; i++) {
			float got;

			is[HALF_NUMBERS + i] = _mesa_half_to_float(_mesa_float_to_half(half_value(&steps[i], is)));
			memcpy(&got, run.buffer[1] + 4 * (l * HALF_STEPS + i), 4);
			test_check(got == is[HALF_NUMBERS + i], nir_op_infos[steps[i].op].name, fui(got), fui(is[HALF_NUMBERS + i]));
		}
	}
}

/* for (half at = -1; at <= 1; at += step) sum += at: how often, where it ends, and the sum of floats. As shaders have it, so
 * that Mesa may change what a float loses, and only our own word keeps it from a half; and the old half is read when the
 * next one is made already */
static void
half_loop(void)
{
	nir_builder b = test_shader("a loop that counts in halves", HALF_LANES, 1, 1);
	nir_variable *at = nir_local_variable_create(b.impl, glsl_float16_t_type(), "at"), *times = nir_local_variable_create(b.impl, glsl_uint_type(), "times");
	nir_variable *sum = nir_local_variable_create(b.impl, glsl_float_type(), "sum");
	nir_def *lane = nir_load_local_invocation_index(&b), *step, *old;

	b.fp_math_ctrl = nir_fp_preserve_sz_inf_nan;
	step = nir_f2f16(&b, nir_frcp(&b, nir_u2f32(&b, nir_iadd_imm(&b, lane, 1))));
	memset(&run, 0, sizeof(run));
	run.groups[0] = run.groups[1] = run.groups[2] = 1;
	nir_store_var(&b, at, nir_imm_float16(&b, -1), 1);
	nir_store_var(&b, times, nir_imm_int(&b, 0), 1);
	nir_store_var(&b, sum, nir_imm_float(&b, 0), 1);
	nir_push_loop(&b);
	nir_store_var(&b, times, nir_iadd_imm(&b, nir_load_var(&b, times), 1), 1);
	old = nir_f2f32(&b, nir_load_var(&b, at));
	nir_store_var(&b, at, nir_fadd(&b, nir_load_var(&b, at), step), 1);
	nir_store_var(&b, sum, nir_fadd(&b, nir_load_var(&b, sum), old), 1);
	nir_break_if(&b, nir_flt(&b, nir_imm_float16(&b, 1), nir_load_var(&b, at)));
	nir_pop_loop(&b, NULL);
	test_store(&b, nir_vec3(&b, nir_load_var(&b, times), nir_f2f32(&b, nir_load_var(&b, at)), nir_load_var(&b, sum)), 1, nir_imul_imm(&b, lane, 12));
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned l = 0; l < HALF_LANES; l++) {
		const float by = _mesa_half_to_float(_mesa_float_to_half(1.0f / (float)(l + 1)));
		uint32_t want = 0, got[3];
		float is = -1, all = 0;

		do {
			all += is;
			is = _mesa_half_to_float(_mesa_float_to_half(is + by));
			want++;
		} while (is <= 1);
		memcpy(got, run.buffer[1] + 12 * l, 12);
		test_check(got[0] == want, "times around", got[0], want);
		test_check(got[1] == fui(is), "where a loop ends", got[1], fui(is));
		test_check(got[2] == fui(all), "a sum of halves", got[2], fui(all));
	}
}

/* a float that is made a half and read as itself, too */
static void
half_both(void)
{
	nir_builder b = test_shader("a float and its half", HALF_LANES, 1, 1);
	nir_def *lane = nir_load_local_invocation_index(&b), *whole = nir_fadd_imm(&b, nir_u2f32(&b, lane), 0.1);
	nir_def *half = nir_f2f16(&b, whole);

	memset(&run, 0, sizeof(run));
	run.groups[0] = run.groups[1] = run.groups[2] = 1;
	test_store(&b, nir_vec2(&b, whole, nir_f2f32(&b, half)), 1, nir_imul_imm(&b, lane, 8));
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned l = 0; l < HALF_LANES; l++) {
		const float is = (float)l + 0.1f, as_half = _mesa_half_to_float(_mesa_float_to_half(is));
		uint32_t got[2];

		memcpy(got, run.buffer[1] + 8 * l, 8);
		test_check(got[0] == fui(is), "a float that is a half, too", got[0], fui(is));
		test_check(got[1] == fui(as_half), "the half of a float", got[1], fui(as_half));
	}
}

void
test_halves(void)
{
	for (unsigned i = 0; i < 40; i++) {
		half_chain();
	}
	half_loop();
	half_both();
}
