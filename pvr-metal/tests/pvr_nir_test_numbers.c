/* SPDX-License-Identifier: MIT-0 */
/* What NIR leaves open and Apple's GPU does not: numbers that do not fit where they go, and powers of those below 0. */
#include "pvr_nir_test.h"

#include "util/half_float.h"

#include <math.h>

static const float numbers[] = { 0, -0.0f, 0.75f, -0.75f, 1.5f, 2, 3, -1, -2, -3, 100.9f, 127.5f, 128, -128.5f, -129, 254.9f, 256, 300, 32767, 32768,
	-32768, -32769, 40000, 65504, 65535, 65536, -65504, 1e9f, -1e9f, INFINITY, -INFINITY, NAN };
static const float exponents[] = { 0, 1, 2, 3, 4, 5, -1, -2, -3, 0.5f, 0.25f, -0.5f, 1.5f, 3.2f, -1.1f, 2.2f, 0.4545f, 2.4f, -0.75f,
	-2.5f, 0.125f };

static struct run run;

/* what a whole number between least and most is of f */
static int32_t
numbers_stop(float f, float least, float most)
{
	return isnan(f) ? 0 : f < least ? (int32_t)least : f > most ? (int32_t)most : (int32_t)f;
}

/* of floats of `from` bits, four at a time as a shader's vectors are */
static void
numbers_fit(unsigned from)
{
	nir_builder b = test_shader("numbers that fit", ARRAY_SIZE(numbers) / 4, 1, 1);
	nir_def *x, *at, *is[4];

	memset(&run, 0, sizeof(run));
	run.groups[0] = run.groups[1] = run.groups[2] = 1;
	memcpy(run.buffer[0], numbers, sizeof(numbers));
	at = nir_imul_imm(&b, nir_load_local_invocation_index(&b), 16);
	x = nir_f2fN(&b, nir_load_ssbo(&b, 4, 32, nir_imm_int(&b, 0), at, .align_mul = 16), from);
	is[0] = nir_i2i32(&b, nir_f2i8(&b, x));
	is[1] = nir_u2u32(&b, nir_f2u8(&b, x));
	is[2] = nir_i2i32(&b, nir_f2i16(&b, x));
	is[3] = nir_u2u32(&b, nir_f2u16(&b, x));
	for (unsigned i = 0; i < 4; i++) {
		nir_store_ssbo(&b, is[i], nir_imm_int(&b, 1), nir_iadd_imm(&b, at, 512 * i), .align_mul = 16);
	}
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned n = 0; n < ARRAY_SIZE(numbers); n++) {
		const float f = from == 16 ? _mesa_half_to_float(_mesa_float_to_half(numbers[n])) : numbers[n];
		const int32_t want[4] = { numbers_stop(f, -128, 127), numbers_stop(f, 0, 255), numbers_stop(f, -32768, 32767), numbers_stop(f, 0, 65535) };

		for (unsigned i = 0; i < 4; i++) {
			int32_t got;

			memcpy(&got, run.buffer[1] + 512 * i + 4 * n, 4);
			test_check(got == want[i], "a number that fits", (uint32_t)got, (uint32_t)want[i]);
		}
	}
}

/* the exponents of no whole numbers for which a constant one forgets the sign, as Apple's compiler has it */
static bool
numbers_unsigned(float exponent)
{
	static const float they[] = { 2.2f, 0.4545f, 2.4f, -0.75f, -2.5f, 0.125f };

	for (unsigned i = 0; i < ARRAY_SIZE(they); i++) {
		if (exponent == they[i]) {
			return true;
		}
	}
	return false;
}

/* known: the shader has the exponent, as nearly all have */
static void
numbers_power(float exponent, bool known)
{
	nir_builder b = test_shader("powers", 11, 1, 1);
	nir_def *at, *x, *y;

	memset(&run, 0, sizeof(run));
	run.groups[0] = run.groups[1] = run.groups[2] = 1;
	memcpy(run.buffer[0], numbers, sizeof(numbers));
	memcpy(run.buffer[0] + 512, &exponent, 4);
	at = nir_imul_imm(&b, nir_load_local_invocation_index(&b), 4);
	x = test_load(&b, 1, 32, 0, at);
	y = known ? nir_imm_float(&b, exponent) : test_load(&b, 1, 32, 0, nir_imm_int(&b, 512));
	test_store(&b, nir_fpow(&b, x, y), 1, at);
	if (!test_run(&b, &run)) {
		return;
	}
	/* 0 has no logarithm, and what it is to the power of 0 is nobody's business */
	for (unsigned n = 2; n < 11; n++) {
		const float want = powf(known && numbers_unsigned(exponent) ? fabsf(numbers[n]) : numbers[n], exponent);
		float got;

		memcpy(&got, run.buffer[1] + 4 * n, 4);
		test_check((isnan(want) && isnan(got)) || fabsf(got - want) <= 2e-5f * fabsf(want), "a power", fui(got), fui(want));
	}
}

void
test_numbers(void)
{
	numbers_fit(32);
	numbers_fit(16);
	for (unsigned i = 0; i < ARRAY_SIZE(exponents); i++) {
		numbers_power(exponents[i], true);
		numbers_power(exponents[i], false);
	}
}
