/* SPDX-License-Identifier: MIT-0 */
/* Arithmetic from NIR: which part takes an operation, and floating point. */
#include "pvr_nir_select.h"

/* fneg and fabs in front of an operand are part of the operand, and so is that it is a half */
struct pvr_nir_float
pvr_nir_float_src(struct pvr_nir *c, const nir_alu_instr *alu, unsigned n)
{
	struct pvr_nir_float s = { .reg = PVR_ZERO, .format = PVR_FORMAT_FLOAT };
	const nir_alu_instr *half;
	const nir_def *def = alu->src[n].src.ssa;
	unsigned component = alu->src[n].swizzle[0];

	while (nir_def_is_alu(def)) {
		const nir_alu_instr *from = nir_def_as_alu((nir_def *)def);

		if (def->bit_size != 32 || (from->op != nir_op_fneg && from->op != nir_op_fabs) || pvr_nir_can_change(from->src[0].src.ssa)) {
			break;
		}
		if (from->op == nir_op_fabs) {
			s.abs = true;
		} else if (!s.abs) {
			s.neg = !s.neg;
		}
		def = from->src[0].src.ssa;
		component = from->src[0].swizzle[component];
	}
	half = pvr_nir_from_half(def);
	if (half != NULL) {
		s.format = PVR_FORMAT_HALF;
		component = half->src[0].swizzle[component];
		def = half->src[0].src.ssa;
	}
	s.reg = pvr_nir_word(c, def, component);
	return s;
}

struct pvr_instruction
pvr_nir_float_with(struct pvr_instruction in, struct pvr_nir_float s0, struct pvr_nir_float s1, struct pvr_nir_float s2)
{
	in.field[PVR_S0_ABS] = s0.abs;
	in.field[PVR_S0_NEG] = s0.neg;
	in.field[PVR_S1_ABS] = s1.abs;
	in.field[PVR_S2_ABS] = s2.abs;
	in.field[PVR_S2_NEG] = s2.neg;
	in.field[PVR_S0_FMT] = s0.format;
	in.field[PVR_S1_FMT] = s1.format;
	in.field[PVR_S2_FMT] = s2.format;
	return in;
}

/* the instruction for one of the floating-point part; its result is for the caller to say. False: none of its own */
static bool
pvr_nir_float_make(struct pvr_nir *c, const nir_alu_instr *alu, struct pvr_instruction *out)
{
	const struct pvr_nir_float none = { .reg = PVR_ZERO, .format = PVR_FORMAT_FLOAT };
	struct pvr_nir_float a, b, d;

	switch (alu->op) {
	case nir_op_fadd:
		a = pvr_nir_float_src(c, alu, 0);
		b = pvr_nir_float_src(c, alu, 1);
		*out = pvr_nir_float_with(pvr_make_float(PVR_FLOAT_ADD, PVR_NOWHERE, a.reg, PVR_ZERO, b.reg), a, none, b);
		return true;
	case nir_op_fmul:
	case nir_op_ffma:
		/* the second factor cannot be turned round, but then the first one can */
		a = pvr_nir_float_src(c, alu, 0);
		b = pvr_nir_float_src(c, alu, 1);
		a.neg ^= b.neg;
		d = alu->op == nir_op_ffma ? pvr_nir_float_src(c, alu, 2) : none;
		*out = pvr_nir_float_with(pvr_make_float(alu->op == nir_op_ffma ? PVR_FLOAT_MAD : PVR_FLOAT_MUL, PVR_NOWHERE, a.reg, b.reg, d.reg), a, b, d);
		return true;
	case nir_op_fmin:
	case nir_op_fmax:
		a = pvr_nir_float_src(c, alu, 0);
		b = pvr_nir_float_src(c, alu, 1);
		*out = alu->op == nir_op_fmin ? pvr_make_float_least(PVR_NOWHERE, a.reg, b.reg) : pvr_make_float_most(PVR_NOWHERE, a.reg, b.reg);
		*out = pvr_nir_float_with(*out, a, none, b);
		return true;
	case nir_op_fneg:
	case nir_op_fabs:
	case nir_op_fsat:
	case nir_op_ffloor:
		a = pvr_nir_float_src(c, alu, 0);
		*out = pvr_make_move(PVR_NOWHERE, a.reg);
		out->field[PVR_SAT] = alu->op == nir_op_fsat;
		out->field[PVR_S2_FLOOR] = alu->op == nir_op_ffloor;
		a.neg = alu->op == nir_op_fneg ? !a.neg : a.neg && alu->op != nir_op_fabs;
		a.abs |= alu->op == nir_op_fabs;
		*out = pvr_nir_float_with(*out, none, none, a);
		return true;
	case nir_op_ffract:
		a = pvr_nir_float_src(c, alu, 0);
		*out = pvr_nir_float_with(pvr_make_float(PVR_FLOAT_FRACT, PVR_NOWHERE, a.reg, PVR_ZERO, PVR_ZERO), a, none, none);
		return true;
	default:
		return false;
	}
}

/* what becomes a half right away is put there as one */
bool
pvr_nir_alu_float(struct pvr_nir *c, nir_alu_instr *alu)
{
	nir_alu_instr *half = pvr_nir_for_half(alu);
	struct pvr_instruction in;
	struct pvr_register to;

	if (alu->def.bit_size != 32 || !pvr_nir_float_make(c, alu, &in)) {
		return false;
	}
	to = pvr_nir_make(c, half != NULL ? &half->def : &alu->def);
	in.field[PVR_DST_BANK] = to.bank;
	in.field[PVR_DST] = to.index;
	in.field[PVR_DST_FMT] = half != NULL ? PVR_FORMAT_HALF : PVR_FORMAT_FLOAT;
	pvr_ir_put(&c->ir, in);
	return true;
}

static bool
pvr_nir_alu_math(struct pvr_nir *c, const nir_alu_instr *alu, struct pvr_register to)
{
	enum pvr_math_fn fn;

	switch (alu->op) {
	case nir_op_frcp: fn = PVR_MATH_RCP; break;
	case nir_op_frsq: fn = PVR_MATH_RSQRT; break;
	case nir_op_flog2: fn = PVR_MATH_LOG2; break;
	case nir_op_fexp2: fn = PVR_MATH_EXP2; break;
	case nir_op_fsin: fn = PVR_MATH_SIN; break;
	case nir_op_fcos: fn = PVR_MATH_COS; break;
	default: return false;
	}
	pvr_ir_put(&c->ir, pvr_make_math(fn, to, pvr_nir_alu_src(c, alu, 0)));
	return true;
}

/* operations that only say where something is: no instruction, unless it could be written over before it is read */
static bool
pvr_nir_alu_same(struct pvr_nir *c, nir_alu_instr *alu)
{
	struct pvr_register words[NIR_MAX_VEC_COMPONENTS * 2];
	unsigned n = 0, first = 0;

	switch (alu->op) {
	case nir_op_unpack_64_2x32_split_y:
		first = 1;
		break;
	case nir_op_mov:
	case nir_op_unpack_64_2x32_split_x:
	case nir_op_unpack_32_2x16_split_x:
	case nir_op_pack_64_2x32_split:
	case nir_op_u2u8:
	case nir_op_u2u16:
	case nir_op_i2i8:
	case nir_op_i2i16:
		break;
	default:
		if (!nir_op_is_vec(alu->op)) {
			return false;
		}
	}
	/* fewer bits than were there: the ones above are nobody's business */
	if ((nir_op_infos[alu->op].is_conversion && alu->src[0].src.ssa->bit_size < alu->def.bit_size)) {
		return false;
	}
	if (alu->op == nir_op_mov) {
		for (unsigned i = 0; i < alu->def.num_components; i++) {
			for (unsigned w = 0; w < pvr_nir_words(&alu->def); w++) {
				words[n++] = pvr_nir_word(c, alu->src[0].src.ssa, alu->src[0].swizzle[i] * pvr_nir_words(&alu->def) + w);
			}
		}
	} else {
		unsigned each = alu->op == nir_op_pack_64_2x32_split ? 1 : pvr_nir_words(&alu->def);

		for (unsigned i = 0; i < nir_op_infos[alu->op].num_inputs; i++) {
			for (unsigned w = 0; w < each; w++) {
				words[n++] = pvr_ir_word(pvr_nir_alu_src(c, alu, i), first + w);
			}
		}
	}
	for (unsigned i = 0; i < nir_op_infos[alu->op].num_inputs; i++) {
		if (pvr_nir_can_change(alu->src[i].src.ssa)) {
			struct pvr_register copy = pvr_ir_value(&c->ir, n);

			for (unsigned w = 0; w < n; w++) {
				pvr_nir_move(c, pvr_ir_word(copy, w), words[w]);
				words[w] = pvr_ir_word(copy, w);
			}
			break;
		}
	}
	pvr_nir_same(c, &alu->def, words);
	return true;
}

bool
pvr_nir_alu(struct pvr_nir *c, nir_alu_instr *alu)
{
	struct pvr_register to;

	if (pvr_nir_alu_same(c, alu)) {
		return true;
	}
	if (alu->def.num_components != 1 || alu->def.bit_size == 64) {
		return pvr_ir_stop(&c->ir, "arithmetic on more than one register");
	}
	if (c->at[alu->def.index] != NULL || pvr_nir_alu_float(c, alu)) {       /* the first: a half that is there already */
		return true;
	}
	to = pvr_nir_make(c, &alu->def);
	if (pvr_nir_alu_math(c, alu, to) || pvr_nir_alu_integer(c, alu, to) || pvr_nir_alu_bits(c, alu, to) ||
	    pvr_nir_alu_convert(c, alu, to) || pvr_nir_alu_compare(c, alu, to)) {
		return true;
	}
	return pvr_ir_stop(&c->ir, nir_op_infos[alu->op].name);
}
