/* SPDX-License-Identifier: MIT-0 */
/* Whole numbers, bits and conversions from NIR. */
#include "pvr_nir_select.h"

/* a byte or a half of a word, with its sign or without */
static void
pvr_nir_part(struct pvr_nir *c, struct pvr_register to, struct pvr_register from, enum pvr_type type, uint32_t part)
{
	struct pvr_instruction in = pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_S32, to, from, PVR_ZERO, PVR_ZERO);

	in.field[PVR_S0_TYPE] = type;
	in.field[PVR_S0_PART] = part;
	pvr_ir_put(&c->ir, in);
}

static bool
pvr_nir_extract(struct pvr_nir *c, nir_alu_instr *alu, enum pvr_type type, struct pvr_register to)
{
	if (!nir_src_is_const(alu->src[1].src)) {
		return pvr_ir_stop(&c->ir, "a part of a word that is not a constant one");
	}
	pvr_nir_part(c, to, pvr_nir_alu_src(c, alu, 0), type, (uint32_t)nir_alu_src_as_uint(alu->src[1]));
	return true;
}

bool
pvr_nir_alu_integer(struct pvr_nir *c, nir_alu_instr *alu, struct pvr_register to)
{
	struct pvr_register s[3] = { PVR_ZERO, PVR_ZERO, PVR_ZERO };
	struct pvr_instruction in;

	for (unsigned i = 0; i < nir_op_infos[alu->op].num_inputs && i < 3; i++) {
		s[i] = pvr_nir_alu_src(c, alu, i);
	}
	switch (alu->op) {
	case nir_op_iadd:
		pvr_ir_put(&c->ir, pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, to, s[0], s[1], PVR_ZERO));
		return true;
	case nir_op_imul:
		pvr_ir_put(&c->ir, pvr_make_integer(PVR_INTEGER_MUL, PVR_TYPE_U32, to, s[0], PVR_ZERO, s[1]));
		return true;
	case nir_op_ineg:
	case nir_op_iabs:
		in = pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_S32, to, s[0], PVR_ZERO, PVR_ZERO);
		in.field[alu->op == nir_op_ineg ? PVR_S0_NEG : PVR_S0_ABS] = 1;
		pvr_ir_put(&c->ir, in);
		return true;
	case nir_op_umul_high:
	case nir_op_imul_high:
		pvr_ir_put(&c->ir, pvr_make_product_top(alu->op == nir_op_umul_high ? PVR_TYPE_U32 : PVR_TYPE_S32, to, s[0], s[1]));
		return true;
	case nir_op_extract_u8: return pvr_nir_extract(c, alu, PVR_TYPE_U8, to);
	case nir_op_extract_i8: return pvr_nir_extract(c, alu, PVR_TYPE_S8, to);
	case nir_op_extract_u16: return pvr_nir_extract(c, alu, PVR_TYPE_U16, to);
	case nir_op_extract_i16: return pvr_nir_extract(c, alu, PVR_TYPE_S16, to);
	case nir_op_unpack_32_2x16_split_y: pvr_nir_part(c, to, s[0], PVR_TYPE_U16, 1); return true;
	default:
		return false;
	}
}

/* the lower half of `low` with that of `high` above it */
static void
pvr_nir_halves(struct pvr_nir *c, struct pvr_register to, struct pvr_register low, struct pvr_register high)
{
	struct pvr_instruction in = pvr_make_logic((PVR_LOGIC_A & PVR_LOGIC_C) | (PVR_LOGIC_B & ~PVR_LOGIC_A & 0xffff), to,
	    pvr_ir_number(&c->ir, 16), high, low);

	in.field[PVR_NO_MASK] = 0;
	in.field[PVR_MASK_WIDTH] = PVR_BITS_S0;
	in.field[PVR_MASK_PLACE] = PVR_BITS_NOTHING;
	in.field[PVR_LEFT_BY] = PVR_BITS_S0;
	in.field[PVR_LANE1_HOW] = PVR_LANE1_LEFT;
	pvr_ir_put(&c->ir, in);
}

bool
pvr_nir_alu_bits(struct pvr_nir *c, nir_alu_instr *alu, struct pvr_register to)
{
	struct pvr_register s[3] = { PVR_ZERO, PVR_ZERO, PVR_ZERO };
	struct pvr_instruction in;

	for (unsigned i = 0; i < nir_op_infos[alu->op].num_inputs && i < 3; i++) {
		s[i] = pvr_nir_alu_src(c, alu, i);
	}
	switch (alu->op) {
	case nir_op_iand: in = pvr_make_logic(PVR_LOGIC_A & PVR_LOGIC_B, to, s[0], s[1], PVR_ZERO); break;
	case nir_op_ior: in = pvr_make_logic(PVR_LOGIC_A | PVR_LOGIC_B, to, s[0], s[1], PVR_ZERO); break;
	case nir_op_ixor: in = pvr_make_logic(PVR_LOGIC_A ^ PVR_LOGIC_B, to, s[0], s[1], PVR_ZERO); break;
	case nir_op_inot: in = pvr_make_logic(~PVR_LOGIC_A & 0xffff, to, s[0], PVR_ZERO, PVR_ZERO); break;
	case nir_op_ishl: in = pvr_make_shift_left(to, s[0], s[1]); break;
	case nir_op_ushr: in = pvr_make_shift_right(PVR_SHIFT_RIGHT, to, s[0], s[1]); break;
	case nir_op_ishr: in = pvr_make_shift_right(PVR_SHIFT_RIGHT_SIGNED, to, s[0], s[1]); break;
	case nir_op_ubfe: in = pvr_make_extract(false, to, s[0], s[1], s[2]); break;
	case nir_op_ibfe: in = pvr_make_extract(true, to, s[0], s[1], s[2]); break;
	case nir_op_bitfield_reverse: in = pvr_make_reverse(to, s[0]); break;
	case nir_op_pack_32_2x16_split: pvr_nir_halves(c, to, s[0], s[1]); return true;
	case nir_op_bit_count:
	case nir_op_ufind_msb:
	case nir_op_find_lsb:
		in = pvr_make_count(alu->op == nir_op_bit_count ? PVR_COUNT_SET : alu->op == nir_op_ufind_msb ? PVR_COUNT_TOP : PVR_COUNT_ABOVE,
		    alu->op == nir_op_find_lsb, to, s[0]);
		break;
	default:
		return false;
	}
	pvr_ir_put(&c->ir, in);
	return true;
}

static enum pvr_type
pvr_nir_narrow(unsigned bits, bool with_sign)
{
	return bits == 8 ? (with_sign ? PVR_TYPE_S8 : PVR_TYPE_U8) : (with_sign ? PVR_TYPE_S16 : PVR_TYPE_U16);
}

/* a whole number of any width into a float. The converter takes words */
static void
pvr_nir_to_float(struct pvr_nir *c, nir_alu_instr *alu, bool with_sign, struct pvr_register to)
{
	struct pvr_register from = pvr_nir_alu_src(c, alu, 0), whole = from;
	unsigned bits = alu->src[0].src.ssa->bit_size;

	if (bits != 32) {
		whole = pvr_ir_value(&c->ir, 1);
		pvr_nir_part(c, whole, from, pvr_nir_narrow(bits, with_sign), 0);
	}
	pvr_ir_put(&c->ir, pvr_make_convert(with_sign ? PVR_S32_TO_FLOAT : PVR_U32_TO_FLOAT, 1, to, whole));
}

/* a float from one of a register's halves, or into one of them */
static struct pvr_instruction
pvr_nir_half(struct pvr_register to, enum pvr_float_format to_format, struct pvr_register from, enum pvr_float_format from_format)
{
	struct pvr_instruction in = pvr_make_move(to, from);

	in.field[PVR_DST_FMT] = to_format;
	in.field[PVR_S2_FMT] = from_format;
	return in;
}

bool
pvr_nir_alu_convert(struct pvr_nir *c, nir_alu_instr *alu, struct pvr_register to)
{
	struct pvr_register from = pvr_nir_alu_src(c, alu, 0), both;
	unsigned bits = alu->src[0].src.ssa->bit_size;

	switch (alu->op) {
	case nir_op_u2u32:
	case nir_op_u2u16:
		pvr_nir_part(c, to, from, pvr_nir_narrow(bits, false), 0);
		return true;
	case nir_op_i2i32:
	case nir_op_i2i16:
		pvr_nir_part(c, to, from, pvr_nir_narrow(bits, true), 0);
		return true;
	case nir_op_i2f32: pvr_nir_to_float(c, alu, true, to); return true;
	case nir_op_u2f32: pvr_nir_to_float(c, alu, false, to); return true;
	case nir_op_f2i32: pvr_ir_put(&c->ir, pvr_make_convert(PVR_FLOAT_TO_S32, 1, to, from)); return true;
	case nir_op_f2u32: pvr_ir_put(&c->ir, pvr_make_convert(PVR_FLOAT_TO_U32, 1, to, from)); return true;
	case nir_op_b2i32:
	case nir_op_b2i16:
	case nir_op_b2i8:
		pvr_ir_put(&c->ir, pvr_make_logic(PVR_LOGIC_A & PVR_LOGIC_B, to, from, pvr_ir_number(&c->ir, 1), PVR_ZERO));
		return true;
	case nir_op_b2f32:
		pvr_ir_put(&c->ir, pvr_make_integer_choice(PVR_COMPARE_ZERO, PVR_TYPE_U32, to, from, PVR_ZERO, PVR_ZERO, pvr_ir_number(&c->ir, 0x3f800000)));
		return true;
	case nir_op_f2f16:
	case nir_op_f2f16_rtne:
		pvr_ir_put(&c->ir, pvr_nir_half(to, PVR_FORMAT_HALF, from, PVR_FORMAT_FLOAT));
		return true;
	case nir_op_f2f32:
		pvr_ir_put(&c->ir, pvr_nir_half(to, PVR_FORMAT_FLOAT, from, PVR_FORMAT_HALF));
		return true;
	case nir_op_pack_half_2x16_split:
		/* in a register of its own: the other half may still be read from `to` */
		both = pvr_ir_value(&c->ir, 1);
		pvr_ir_put(&c->ir, pvr_nir_half(both, PVR_FORMAT_HALF, from, PVR_FORMAT_FLOAT));
		pvr_ir_put(&c->ir, pvr_nir_half(both, PVR_FORMAT_HIGH_HALF, pvr_nir_alu_src(c, alu, 1), PVR_FORMAT_FLOAT));
		pvr_nir_move(c, to, both);
		return true;
	default:
		return false;
	}
}
