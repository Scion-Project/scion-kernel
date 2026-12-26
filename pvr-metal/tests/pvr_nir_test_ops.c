/* SPDX-License-Identifier: MIT-0 */
/* Each of NIR's operations in a shader of its own, on numbers from a buffer, against NIR's own constant folding. */
#include "pvr_nir_test.h"

#include "nir_constant_expressions.h"
#include "util/half_float.h"

#include <math.h>

enum with {
	ANY,            /* whole numbers of all kinds */
	FLOATS,         /* floats and what is special among them */
	TAME,           /* floats between -100 and 100, and no more than NEAR away from the answer */
	ABOVE_ZERO,     /* ... above 0 */
	PLACES,         /* the second and third are a place and a width that fit into a register */
	DIVISOR,        /* the second is not 0 */
	WHOLE,          /* floats that are in range of the whole number they become */
};

#define OPS_AT_ONCE     64u
#define NEAR            2e-5f

struct operation {
	nir_op op;
	unsigned bits;
	enum with with;
};

static const struct operation ops[] = {
	{ nir_op_fadd, 32, FLOATS }, { nir_op_fmul, 32, FLOATS }, { nir_op_ffma, 32, FLOATS }, { nir_op_fsub, 32, FLOATS },
	{ nir_op_fmin, 32, FLOATS }, { nir_op_fmax, 32, FLOATS }, { nir_op_fneg, 32, FLOATS }, { nir_op_fabs, 32, FLOATS },
	{ nir_op_fsat, 32, FLOATS }, { nir_op_ffloor, 32, FLOATS }, { nir_op_fceil, 32, TAME }, { nir_op_ftrunc, 32, TAME },
	{ nir_op_fround_even, 32, TAME }, { nir_op_ffract, 32, TAME }, { nir_op_fsign, 32, TAME }, { nir_op_flrp, 32, TAME },
	{ nir_op_fdiv, 32, TAME }, { nir_op_frcp, 32, TAME }, { nir_op_frsq, 32, ABOVE_ZERO }, { nir_op_fsqrt, 32, ABOVE_ZERO },
	{ nir_op_flog2, 32, ABOVE_ZERO }, { nir_op_fexp2, 32, TAME }, { nir_op_fsin, 32, TAME }, { nir_op_fcos, 32, TAME },
	{ nir_op_fadd, 16, TAME }, { nir_op_fmul, 16, TAME }, { nir_op_fneg, 16, TAME }, { nir_op_fmax, 16, TAME },
	{ nir_op_flt, 32, FLOATS }, { nir_op_fge, 32, FLOATS }, { nir_op_feq, 32, FLOATS }, { nir_op_fneu, 32, FLOATS },
	{ nir_op_flt, 16, TAME }, { nir_op_fge, 16, TAME },
	{ nir_op_ilt, 32, ANY }, { nir_op_ige, 32, ANY }, { nir_op_ieq, 32, ANY }, { nir_op_ine, 32, ANY },
	{ nir_op_ult, 32, ANY }, { nir_op_uge, 32, ANY },
	{ nir_op_ilt, 16, ANY }, { nir_op_ult, 16, ANY }, { nir_op_ilt, 8, ANY }, { nir_op_uge, 8, ANY }, { nir_op_ieq, 8, ANY },
	{ nir_op_ilt, 64, ANY }, { nir_op_uge, 64, ANY }, { nir_op_ieq, 64, ANY },
	{ nir_op_iadd, 8, ANY }, { nir_op_iadd, 16, ANY }, { nir_op_iadd, 32, ANY }, { nir_op_iadd, 64, ANY },
	{ nir_op_isub, 32, ANY }, { nir_op_isub, 64, ANY }, { nir_op_ineg, 32, ANY }, { nir_op_iabs, 32, ANY }, { nir_op_iabs, 16, ANY },
	{ nir_op_isign, 32, ANY }, { nir_op_imul, 8, ANY }, { nir_op_imul, 16, ANY }, { nir_op_imul, 32, ANY }, { nir_op_imul, 64, ANY },
	{ nir_op_umul_high, 32, ANY }, { nir_op_imul_high, 32, ANY }, { nir_op_umul_2x32_64, 32, ANY }, { nir_op_imul_2x32_64, 32, ANY },
	{ nir_op_udiv, 32, DIVISOR }, { nir_op_idiv, 32, DIVISOR }, { nir_op_umod, 32, DIVISOR }, { nir_op_imod, 32, DIVISOR },
	{ nir_op_irem, 32, DIVISOR }, { nir_op_udiv, 16, DIVISOR }, { nir_op_idiv, 8, DIVISOR }, { nir_op_udiv, 64, DIVISOR },
	{ nir_op_irem, 64, DIVISOR },
	{ nir_op_imin, 32, ANY }, { nir_op_imax, 32, ANY }, { nir_op_umin, 32, ANY }, { nir_op_umax, 32, ANY }, { nir_op_imin, 16, ANY },
	{ nir_op_umax, 8, ANY }, { nir_op_imax, 64, ANY },
	{ nir_op_iand, 32, ANY }, { nir_op_ior, 32, ANY }, { nir_op_ixor, 32, ANY }, { nir_op_inot, 32, ANY }, { nir_op_inot, 8, ANY },
	{ nir_op_iand, 64, ANY }, { nir_op_ior, 16, ANY },
	{ nir_op_ishl, 32, ANY }, { nir_op_ushr, 32, ANY }, { nir_op_ishr, 32, ANY }, { nir_op_ishl, 16, ANY }, { nir_op_ishr, 16, ANY },
	{ nir_op_ushr, 8, ANY }, { nir_op_ishl, 64, ANY }, { nir_op_ushr, 64, ANY }, { nir_op_ishr, 64, ANY },
	{ nir_op_ubitfield_extract, 32, PLACES }, { nir_op_ibitfield_extract, 32, PLACES }, { nir_op_bitfield_insert, 32, PLACES },
	{ nir_op_bitfield_reverse, 32, ANY }, { nir_op_bit_count, 32, ANY }, { nir_op_ufind_msb, 32, ANY }, { nir_op_uclz, 32, ANY }, { nir_op_ifind_msb, 32, ANY },
	{ nir_op_find_lsb, 32, ANY }, { nir_op_uadd_carry, 32, ANY }, { nir_op_usub_borrow, 32, ANY }, { nir_op_uadd_sat, 32, ANY },
	{ nir_op_iadd_sat, 32, ANY }, { nir_op_usub_sat, 32, ANY }, { nir_op_urol, 32, ANY }, { nir_op_uror, 32, ANY },
	{ nir_op_u2u8, 32, ANY }, { nir_op_u2u16, 32, ANY }, { nir_op_u2u32, 8, ANY }, { nir_op_u2u32, 16, ANY }, { nir_op_u2u64, 32, ANY },
	{ nir_op_i2i8, 32, ANY }, { nir_op_i2i16, 8, ANY }, { nir_op_i2i32, 8, ANY }, { nir_op_i2i32, 16, ANY }, { nir_op_i2i64, 32, ANY },
	{ nir_op_i2i32, 64, ANY }, { nir_op_i2f32, 32, ANY }, { nir_op_u2f32, 32, ANY }, { nir_op_i2f32, 8, ANY }, { nir_op_u2f32, 16, ANY },
	{ nir_op_f2i32, 32, WHOLE }, { nir_op_f2u32, 32, WHOLE }, { nir_op_f2f16, 32, TAME }, { nir_op_f2f32, 16, TAME },
	{ nir_op_i2f16, 32, ANY }, { nir_op_u2f16, 32, ANY }, { nir_op_i2f16, 16, ANY }, { nir_op_u2f16, 16, ANY }, { nir_op_i2f16, 8, ANY },
	{ nir_op_u2f16, 8, ANY }, { nir_op_f2i32, 16, WHOLE }, { nir_op_f2u32, 16, WHOLE }, { nir_op_f2i16, 32, WHOLE }, { nir_op_f2u16, 32, WHOLE },
	{ nir_op_f2i16, 16, WHOLE }, { nir_op_f2u16, 16, WHOLE }, { nir_op_f2i8, 32, WHOLE }, { nir_op_f2u8, 16, WHOLE },
	{ nir_op_b2f16, 1, ANY }, { nir_op_b2f32, 1, ANY }, { nir_op_b2i32, 1, ANY }, { nir_op_b2i8, 1, ANY },
	{ nir_op_pack_half_2x16_split, 32, TAME }, { nir_op_pack_64_2x32_split, 32, ANY }, { nir_op_unpack_64_2x32_split_x, 64, ANY },
	{ nir_op_unpack_64_2x32_split_y, 64, ANY }, { nir_op_pack_32_2x16_split, 16, ANY }, { nir_op_unpack_32_2x16_split_x, 32, ANY },
	{ nir_op_unpack_32_2x16_split_y, 32, ANY },
};

static uint32_t
ops_float(enum with with)
{
	static const float odd[] = { 0.0f, -0.0f, 1.0f, -1.0f, 0.5f, 2.0f, 1.5f, 1e30f, -1e30f, 1e-30f, INFINITY, -INFINITY };

	if (with == FLOATS && test_random() % 4 == 0) {
		return fui(odd[test_random() % ARRAY_SIZE(odd)]);
	}
	if (with == ABOVE_ZERO) {
		return fui((float)(test_random() % 100000 + 1) / 997.0f);
	}
	return fui((float)(int32_t)(test_random() % 200001 - 100000) / 1009.0f);
}

static uint64_t
ops_whole(const struct operation *o, unsigned bits)
{
	const nir_alu_type to = nir_op_infos[o->op].output_type;
	/* a byte and a half have room for these; three quarters of them below */
	const uint32_t whole = bits == 16 || nir_alu_type_get_type_size(to) != 32 ? test_random() % 160u : test_random() >> (1 + test_random() % 30);
	const float f = (float)whole * (nir_alu_type_get_base_type(to) == nir_type_int && test_random() % 2 ? -0.75f : 0.75f);

	return bits == 16 ? _mesa_float_to_half(f) : fui(f);
}

/* what an operand can be */
static uint64_t
ops_operand(const struct operation *o, unsigned n, unsigned bits)
{
	uint64_t value;
	uint32_t f;

	switch (o->with) {
	case FLOATS:
	case TAME:
	case ABOVE_ZERO:
		f = ops_float(o->with);
		return bits == 16 ? _mesa_float_to_half(uif(f)) : f;
	case WHOLE:
		return ops_whole(o, bits);
	case PLACES:
		return nir_op_infos[o->op].num_inputs - n <= 2 ? test_random() % 17 : test_number(bits);
	case DIVISOR:
		value = test_number(bits);
		return n == 1 && value == 0 ? 1 : value;
	default:
		return bits == 1 ? test_random() & 1u : test_number(bits);
	}
}

static nir_def *
ops_load(nir_builder *b, unsigned bits, nir_def *at)
{
	return bits == 1 ? nir_ine_imm(b, test_load(b, 1, 32, 0, at), 0) : test_load(b, 1, bits, 0, at);
}

static unsigned
ops_bits(const struct operation *o, unsigned n)
{
	unsigned sized = nir_alu_type_get_type_size(nir_op_infos[o->op].input_types[n]);

	return sized != 0 ? sized : o->bits;
}

static bool
ops_same(const struct operation *o, unsigned bits, uint64_t got, uint64_t want)
{
	bool of_floats = nir_alu_type_get_base_type(nir_op_infos[o->op].output_type) == nir_type_float;
	float g, w;

	if (got == want) {
		return true;
	}
	if (!of_floats) {
		return false;
	}
	g = bits == 16 ? _mesa_half_to_float((uint16_t)got) : uif((uint32_t)got);
	w = bits == 16 ? _mesa_half_to_float((uint16_t)want) : uif((uint32_t)want);
	if ((isnan(w) && isnan(g)) || g == w) {
		return true;
	}
	if (o->with != TAME && o->with != ABOVE_ZERO) {
		return false;
	}
	return fabsf(g - w) <= (bits == 16 ? 2e-3f : NEAR) * MAX2(fabsf(w), 1.0f);
}

static void
ops_test(const struct operation *o, struct run *run)
{
	const nir_op_info *info = &nir_op_infos[o->op];
	nir_const_value in[OPS_AT_ONCE][4];
	nir_def *src[4] = { NULL }, *which, *result;
	nir_builder b = test_shader(info->name, OPS_AT_ONCE, 1, 1);
	unsigned bits;
	char what[96];

	memset(run, 0, sizeof(*run));
	run->groups[0] = run->groups[1] = run->groups[2] = 1;
	which = nir_load_local_invocation_index(&b);
	for (unsigned n = 0; n < info->num_inputs; n++) {
		bits = ops_bits(o, n);
		for (unsigned i = 0; i < OPS_AT_ONCE; i++) {
			uint64_t value = ops_operand(o, n, bits);

			in[i][n] = nir_const_value_for_raw_uint(value, bits);
			memcpy(run->buffer[0] + 32 * i + 8 * n, &value, 8);
		}
		src[n] = ops_load(&b, bits, nir_iadd_imm(&b, nir_imul_imm(&b, which, 32), 8 * n));
	}
	result = nir_build_alu(&b, o->op, src[0], src[1], src[2], src[3]);
	bits = result->bit_size;
	test_store(&b, bits == 1 ? nir_b2i32(&b, result) : result, 1, nir_imul_imm(&b, which, 8));
	if (!test_run(&b, run)) {
		return;
	}
	for (unsigned i = 0; i < OPS_AT_ONCE; i++) {
		nir_const_value *from[4] = { &in[i][0], &in[i][1], &in[i][2], &in[i][3] }, want;
		unsigned unsized = o->bits;
		uint64_t got;
		uint16_t poison = 0;

		nir_eval_const_opcode(o->op, &want, &poison, 1, unsized, from, 0);
		memcpy(&got, run->buffer[1] + 8 * i, 8);
		snprintf(what, sizeof(what), "%s of %u bits (0x%llx 0x%llx 0x%llx)", info->name, o->bits,
		    (unsigned long long)nir_const_value_as_uint(in[i][0], ops_bits(o, 0)),
		    info->num_inputs > 1 ? (unsigned long long)nir_const_value_as_uint(in[i][1], ops_bits(o, 1)) : 0ull,
		    info->num_inputs > 2 ? (unsigned long long)nir_const_value_as_uint(in[i][2], ops_bits(o, 2)) : 0ull);
		test_check(poison != 0 || ops_same(o, bits, got, bits == 1 ? want.b : nir_const_value_as_uint(want, bits)), what, got,
		    bits == 1 ? want.b : nir_const_value_as_uint(want, bits));
	}
}

void
test_operations(void)
{
	static struct run run;

	for (unsigned i = 0; i < ARRAY_SIZE(ops); i++) {
		ops_test(&ops[i], &run);
	}
}
