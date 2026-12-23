/* SPDX-License-Identifier: MIT-0 */
/* Whole instructions by what they do (pvr_make.h). */
#include "pvr_make.h"

static struct pvr_instruction
pvr_make(enum pvr_kind kind)
{
	return (struct pvr_instruction){ .kind = kind, .field = { [PVR_WHEN] = PVR_ALWAYS } };
}

/* the bank's field and, after it, the number's */
static void
pvr_operand(struct pvr_instruction *in, enum pvr_field bank, struct pvr_register reg)
{
	in->field[bank] = reg.bank;
	in->field[bank + 1] = reg.index;
}

struct pvr_instruction
pvr_make_float(enum pvr_float_op op, struct pvr_register to, struct pvr_register s0, struct pvr_register s1, struct pvr_register s2)
{
	struct pvr_instruction in = pvr_make(PVR_FLOAT);

	pvr_operand(&in, PVR_DST_BANK, to);
	pvr_operand(&in, PVR_S0_BANK, s0);
	pvr_operand(&in, PVR_S1_BANK, s1);
	pvr_operand(&in, PVR_S2_BANK, s2);
	in.field[PVR_DST_FMT] = PVR_FORMAT_FLOAT;
	in.field[PVR_S0_FMT] = PVR_FORMAT_FLOAT;
	in.field[PVR_S1_FMT] = PVR_FORMAT_FLOAT;
	in.field[PVR_S2_FMT] = PVR_FORMAT_FLOAT;
	in.field[PVR_OP] = op;
	return in;
}

struct pvr_instruction
pvr_make_move(struct pvr_register to, struct pvr_register from)
{
	return pvr_make_float(PVR_FLOAT_MOVE, to, PVR_ZERO, PVR_ZERO, from);
}

struct pvr_instruction
pvr_make_float_least(struct pvr_register to, struct pvr_register a, struct pvr_register b)
{
	struct pvr_instruction in = pvr_make_float(PVR_FLOAT_MINMAX, to, a, PVR_ZERO, b);

	in.field[PVR_CMP] = 2;
	in.field[PVR_CMP_TO] = 1;
	return in;
}

struct pvr_instruction
pvr_make_float_most(struct pvr_register to, struct pvr_register a, struct pvr_register b)
{
	struct pvr_instruction in = pvr_make_float_least(to, a, b);

	in.field[PVR_CMP] = 3;
	return in;
}

struct pvr_instruction
pvr_make_float_compare(enum pvr_float_compare how, struct pvr_register a, struct pvr_register b)
{
	struct pvr_instruction in = pvr_make_float(PVR_FLOAT_COMPARE, PVR_NOWHERE, a, PVR_ZERO, b);

	in.field[PVR_CMP] = how;
	return in;
}

struct pvr_instruction
pvr_make_choice(struct pvr_register to, struct pvr_register if_set, struct pvr_register if_clear)
{
	return pvr_make_float(PVR_FLOAT_SELECT, to, if_clear, PVR_ZERO, if_set);
}

struct pvr_instruction
pvr_make_integer(enum pvr_integer_op op, enum pvr_type type, struct pvr_register to, struct pvr_register s0, struct pvr_register s1,
    struct pvr_register s2)
{
	struct pvr_instruction in = pvr_make(PVR_INTEGER);

	pvr_operand(&in, PVR_DST_BANK, to);
	pvr_operand(&in, PVR_S0_BANK, s0);
	pvr_operand(&in, PVR_S1_BANK, s1);
	pvr_operand(&in, PVR_S2_BANK, s2);
	pvr_operand(&in, PVR_S3_BANK, PVR_ZERO);
	in.field[PVR_S0_TYPE] = type;
	in.field[PVR_S1_TYPE] = op == PVR_INTEGER_ADD || op == PVR_INTEGER_MAD ? type : 0;
	in.field[PVR_S2_TYPE] = op == PVR_INTEGER_MUL || op == PVR_INTEGER_MAD ? type : 0;
	in.field[PVR_OP] = op;
	in.field[PVR_DST_TYPE] = type;
	in.field[PVR_WRITES] = 1;
	return in;
}

struct pvr_instruction
pvr_make_product_top(enum pvr_type type, struct pvr_register to, struct pvr_register a, struct pvr_register b)
{
	struct pvr_instruction in = pvr_make_integer(PVR_INTEGER_MUL, type, PVR_NOWHERE, a, PVR_ZERO, b);

	pvr_operand(&in, PVR_CHAIN_BANK, to);
	in.field[PVR_DST_TYPE] = type == PVR_TYPE_S32 ? PVR_TYPE_S64 : PVR_TYPE_U64;
	return in;
}

struct pvr_instruction
pvr_make_wide_sum(struct pvr_register to, struct pvr_register top, struct pvr_register low, struct pvr_register high,
    enum pvr_type type, struct pvr_register more)
{
	struct pvr_instruction in = pvr_make_integer(PVR_INTEGER_ADD, type, to, low, more, high);

	pvr_operand(&in, PVR_CHAIN_BANK, top);
	in.field[PVR_S0_TYPE] = PVR_TYPE_S64;
	in.field[PVR_DST_TYPE] = PVR_TYPE_S64;
	return in;
}

struct pvr_instruction
pvr_make_integer_compare(enum pvr_compare how, enum pvr_type type, struct pvr_register a, struct pvr_register b)
{
	struct pvr_instruction in = pvr_make_integer(PVR_INTEGER_SELECT, type, PVR_NOWHERE, a, b, PVR_ZERO);

	in.field[PVR_S1_TYPE] = how > PVR_COMPARE_GE_ZERO ? type : 0;
	in.field[PVR_CMP] = how;
	in.field[PVR_PRED] = 1;
	in.field[PVR_WRITES] = 0;
	return in;
}

struct pvr_instruction
pvr_make_integer_choice(enum pvr_compare how, enum pvr_type type, struct pvr_register to, struct pvr_register a, struct pvr_register b,
    struct pvr_register if_true, struct pvr_register if_false)
{
	struct pvr_instruction in = pvr_make_integer(PVR_INTEGER_SELECT, type, to, a, if_true, if_false);

	pvr_operand(&in, PVR_S3_BANK, b);
	if (how > PVR_COMPARE_GE_ZERO) {
		in.field[PVR_S3_TYPE] = type;
		in.field[PVR_S3_ON] = 1;
	}
	in.field[PVR_CMP] = how;
	in.field[PVR_CMP_ON] = 1;
	in.field[PVR_IF_TRUE] = 1;
	in.field[PVR_IF_FALSE] = 2;
	return in;
}

struct pvr_instruction
pvr_make_logic(uint32_t lut, struct pvr_register to, struct pvr_register a, struct pvr_register b, struct pvr_register c)
{
	struct pvr_instruction in = pvr_make(PVR_BITS);

	pvr_operand(&in, PVR_DST_BANK, to);
	pvr_operand(&in, PVR_S0_BANK, a);
	pvr_operand(&in, PVR_S1_BANK, b);
	pvr_operand(&in, PVR_S2_BANK, c);
	pvr_operand(&in, PVR_S3_BANK, PVR_ZERO);
	in.field[PVR_NO_MASK] = 1;
	in.field[PVR_LANE1] = PVR_LANE1_S1;
	in.field[PVR_LANE1_HOW] = PVR_LANE1_PLAIN;
	in.field[PVR_LUT] = lut;
	return in;
}

struct pvr_instruction
pvr_make_shift_left(struct pvr_register to, struct pvr_register what, struct pvr_register by)
{
	struct pvr_instruction in = pvr_make_logic(PVR_LOGIC_B, to, by, what, PVR_ZERO);

	in.field[PVR_NO_MASK] = 0;
	in.field[PVR_LANE1_HOW] = PVR_LANE1_LEFT;
	return in;
}

struct pvr_instruction
pvr_make_shift_right(enum pvr_shift how, struct pvr_register to, struct pvr_register what, struct pvr_register by)
{
	struct pvr_instruction in = pvr_make_logic(PVR_LOGIC_A, to, by, what, PVR_ZERO);

	in.field[PVR_MASK_PLACE] = PVR_BITS_S1;         /* with no mask: s1 itself */
	in.field[PVR_LANE1] = PVR_LANE1_S0;
	in.field[PVR_SHIFT] = how;
	return in;
}

struct pvr_instruction
pvr_make_reverse(struct pvr_register to, struct pvr_register what)
{
	struct pvr_instruction in = pvr_make_logic(PVR_LOGIC_B, to, PVR_ZERO, PVR_ZERO, what);

	in.field[PVR_NO_MASK] = 0;
	in.field[PVR_LANE1] = PVR_LANE1_S2;
	in.field[PVR_LANE1_HOW] = PVR_LANE1_REVERSED;
	return in;
}

struct pvr_instruction
pvr_make_extract(bool with_sign, struct pvr_register to, struct pvr_register what, struct pvr_register place, struct pvr_register width)
{
	struct pvr_instruction in = pvr_make_logic(PVR_LOGIC_A & PVR_LOGIC_B, to, place, what, width);

	in.field[PVR_NO_MASK] = 0;
	in.field[PVR_MASK_WIDTH] = PVR_BITS_S2;
	in.field[PVR_SHIFT] = with_sign ? PVR_SHIFT_RIGHT_SIGNED_FIELD : PVR_SHIFT_RIGHT;
	return in;
}

struct pvr_instruction
pvr_make_mask(struct pvr_register to, struct pvr_register width)
{
	struct pvr_instruction in = pvr_make_logic(PVR_LOGIC_A, to, PVR_ZERO, width, PVR_ZERO);

	in.field[PVR_NO_MASK] = 0;
	in.field[PVR_MASK_WIDTH] = PVR_BITS_S1;
	in.field[PVR_MASK_PLACE] = PVR_BITS_NOTHING;
	in.field[PVR_LANE1] = PVR_LANE1_S0;
	return in;
}

struct pvr_instruction
pvr_make_count(enum pvr_count how, bool other_end, struct pvr_register to, struct pvr_register what)
{
	struct pvr_instruction in = pvr_make_logic(0, PVR_NOWHERE, what, PVR_ZERO, PVR_ZERO);

	pvr_operand(&in, PVR_CHAIN_BANK, to);
	in.field[PVR_NO_MASK] = 0;
	in.field[PVR_LANE1] = PVR_LANE1_S0;
	in.field[PVR_LANE1_HOW] = other_end ? PVR_LANE1_REVERSED : PVR_LANE1_PLAIN;
	in.field[PVR_COUNT] = how;
	return in;
}

struct pvr_instruction
pvr_make_convert(enum pvr_conversion how, uint32_t n, struct pvr_register to, struct pvr_register from)
{
	struct pvr_instruction in = pvr_make(PVR_CONVERT);

	pvr_operand(&in, PVR_DST_BANK, to);
	pvr_operand(&in, PVR_SRC_BANK, from);
	in.field[PVR_X16] = PVR_BANK_NUMBER;
	pvr_operand(&in, PVR_FMT_BANK, pvr_register(PVR_BANK_NUMBER, how));
	pvr_operand(&in, PVR_N_BANK, pvr_register(PVR_BANK_NUMBER, n));
	return in;
}

struct pvr_instruction
pvr_make_math(enum pvr_math_fn fn, struct pvr_register to, struct pvr_register from)
{
	struct pvr_instruction in = pvr_make(PVR_MATH);

	pvr_operand(&in, PVR_DST_BANK, to);
	pvr_operand(&in, PVR_SRC_BANK, from);
	in.field[PVR_FN] = fn;
	return in;
}

static struct pvr_instruction
pvr_make_access(enum pvr_memory_op op, uint32_t words, struct pvr_register address, struct pvr_register offset)
{
	struct pvr_instruction in = pvr_make(PVR_MEMORY);

	in.field[PVR_OP] = op;
	pvr_operand(&in, PVR_ADDR_BANK, address);
	pvr_operand(&in, PVR_OFF_BANK, offset);
	pvr_operand(&in, PVR_ROWS_BANK, pvr_register(PVR_BANK_NUMBER, 1));
	pvr_operand(&in, PVR_BYTES_BANK, pvr_register(PVR_BANK_NUMBER, words * 4u));
	pvr_operand(&in, PVR_STRIDE_BANK, pvr_register(PVR_BANK_NUMBER, 1));
	return in;
}

struct pvr_instruction
pvr_make_load(uint32_t words, struct pvr_register to, struct pvr_register address, struct pvr_register offset)
{
	struct pvr_instruction in = pvr_make_access(PVR_MEMORY_LOAD, words, address, offset);

	pvr_operand(&in, PVR_DST_BANK, to);
	return in;
}

struct pvr_instruction
pvr_make_store(uint32_t words, struct pvr_register from, struct pvr_register address, struct pvr_register offset)
{
	struct pvr_instruction in = pvr_make_access(PVR_MEMORY_STORE, words, address, offset);

	pvr_operand(&in, PVR_DATA_BANK, from);
	return in;
}

struct pvr_instruction
pvr_make_apart(struct pvr_instruction access, uint32_t apart, uint32_t skip)
{
	access.field[PVR_ROWS] = access.field[PVR_BYTES] / 4u;
	access.field[PVR_BYTES] = 4;
	access.field[PVR_STRIDE] = apart;
	access.field[PVR_SKIP] = skip;
	return access;
}

struct pvr_instruction
pvr_make_atomic(enum pvr_atomic_op op, struct pvr_register to, struct pvr_register from, struct pvr_register address,
    struct pvr_register offset)
{
	struct pvr_instruction in = pvr_make_access(PVR_MEMORY_ATOMIC, op == PVR_ATOMIC_COMPARE ? 2 : 1, address, offset);

	pvr_operand(&in, PVR_DST_BANK, to);
	pvr_operand(&in, PVR_DATA_BANK, from);
	pvr_operand(&in, PVR_STRIDE_BANK, PVR_NOWHERE);
	in.field[PVR_ATOMIC] = op;
	in.field[PVR_COHERENT] = 1;
	return in;
}

struct pvr_instruction
pvr_make_texture(enum pvr_texture_op op, struct pvr_register to, struct pvr_register source, struct pvr_register image,
    struct pvr_register sampler)
{
	struct pvr_instruction in = pvr_make(PVR_TEXTURE);

	in.field[PVR_OP] = op;
	pvr_operand(&in, PVR_DST_BANK, to);
	pvr_operand(&in, PVR_SRC_BANK, source);
	pvr_operand(&in, PVR_IMAGE_BANK, image);
	pvr_operand(&in, PVR_SAMPLER_BANK, sampler);
	return in;
}

struct pvr_instruction
pvr_make_texel(uint32_t axes, struct pvr_register to, struct pvr_register at, struct pvr_register image)
{
	struct pvr_instruction in = pvr_make(PVR_TEXEL);

	pvr_operand(&in, PVR_DST_BANK, to);
	pvr_operand(&in, PVR_SRC_BANK, at);
	pvr_operand(&in, PVR_IMAGE_BANK, image);
	in.field[PVR_HAS_X] = axes & 1u;
	in.field[PVR_HAS_Y] = axes >> 1 & 1u;
	in.field[PVR_HAS_Z] = axes >> 2 & 1u;
	return in;
}

struct pvr_instruction
pvr_make_pack(struct pvr_register to, struct pvr_register from, struct pvr_register how)
{
	struct pvr_instruction in = pvr_make_convert(PVR_FLOAT_TO_UNORM8, 4, to, from);

	pvr_operand(&in, PVR_FMT_BANK, how);
	return in;
}

struct pvr_instruction
pvr_make_store_texel(struct pvr_register packed, struct pvr_register texel)
{
	struct pvr_instruction in = pvr_make_access(PVR_MEMORY_STORE_TEXEL, 1, texel, PVR_NOWHERE);

	pvr_operand(&in, PVR_DATA_BANK, packed);
	pvr_operand(&in, PVR_STRIDE_BANK, PVR_NOWHERE);
	return in;
}

struct pvr_instruction
pvr_make_fence(void)
{
	struct pvr_instruction in = pvr_make(PVR_MEMORY);

	in.field[PVR_OP] = PVR_MEMORY_FENCE;
	in.field[PVR_X32] = 2;
	in.field[PVR_COHERENT] = 1;
	return in;
}

struct pvr_instruction
pvr_make_levels(enum pvr_mask_op op, uint32_t n)
{
	struct pvr_instruction in = { .kind = PVR_MASK };

	in.field[PVR_ISSUE] = PVR_ISSUE_SYNC0;
	in.field[PVR_OP] = op;
	in.field[PVR_LEVELS] = n;
	return in;
}

struct pvr_instruction
pvr_make_levels_if(enum pvr_mask_op op, uint32_t n, bool set)
{
	struct pvr_instruction in = pvr_make_levels(op, n);

	in.field[PVR_ASKS] = 1;
	in.field[PVR_ASKS_NOT] = !set;
	return in;
}

struct pvr_instruction
pvr_make_leave(uint32_t level)
{
	struct pvr_instruction in = pvr_make_levels(PVR_MASK_LEAVE, 0);

	in.field[PVR_LEVEL] = level;
	return in;
}

struct pvr_instruction
pvr_make_levels_none(void)
{
	struct pvr_instruction in = pvr_make_levels(PVR_MASK_IN, 0);

	in.field[PVR_FIRST] = 1;
	return in;
}

struct pvr_instruction
pvr_make_flow(enum pvr_flow_op op)
{
	struct pvr_instruction in = { .kind = PVR_FLOW };

	in.field[PVR_OP] = op;
	return in;
}

struct pvr_instruction
pvr_make_branch(enum pvr_when_branch when, int32_t words)
{
	struct pvr_instruction in = pvr_make_flow(PVR_FLOW_BRANCH);

	in.field[PVR_COND] = when;
	in.field[PVR_OFF] = (uint32_t)words & 0x3fffffffu;
	return in;
}
