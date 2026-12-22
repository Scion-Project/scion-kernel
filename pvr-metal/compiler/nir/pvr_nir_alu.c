/* SPDX-License-Identifier: MIT-0 */
/* Arithmetic from NIR: which part takes an operation, and floating point. */
#include "pvr_nir_select.h"

/* fneg and fabs in front of an operand are part of the operand */
static struct pvr_nir_float
pvr_nir_float_src(struct pvr_nir *c, const nir_alu_instr *alu, unsigned n, bool can_turn)
{
	struct pvr_nir_float s = { .reg = PVR_ZERO };
	const nir_def *def = alu->src[n].src.ssa;
	unsigned component = alu->src[n].swizzle[0];

	while (nir_def_is_alu(def)) {
		const nir_alu_instr *from = nir_def_as_alu((nir_def *)def);

		if (def->bit_size != 32 || (from->op != nir_op_fneg && from->op != nir_op_fabs) || pvr_nir_can_change(from->src[0].src.ssa) ||
		    (from->op == nir_op_fneg && !can_turn && !s.abs)) {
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
	s.reg = pvr_nir_word(c, def, component);
	return s;
}

static void
pvr_nir_float_put(struct pvr_nir *c, struct pvr_instruction in, struct pvr_nir_float s0, struct pvr_nir_float s1, struct pvr_nir_float s2)
{
	in.field[PVR_S0_ABS] = s0.abs;
	in.field[PVR_S0_NEG] = s0.neg;
	in.field[PVR_S1_ABS] = s1.abs;
	in.field[PVR_S2_ABS] = s2.abs;
	in.field[PVR_S2_NEG] = s2.neg;
	pvr_ir_put(&c->ir, in);
}

static void
pvr_nir_math(struct pvr_nir *c, const nir_alu_instr *alu, enum pvr_math_fn fn, struct pvr_register to)
{
	pvr_ir_put(&c->ir, pvr_make_math(fn, to, pvr_nir_alu_src(c, alu, 0)));
}

bool
pvr_nir_alu_float(struct pvr_nir *c, nir_alu_instr *alu, struct pvr_register to)
{
	const struct pvr_nir_float none = { .reg = PVR_ZERO };
	struct pvr_nir_float a, b, d;
	struct pvr_instruction in;

	switch (alu->op) {
	case nir_op_fadd:
		a = pvr_nir_float_src(c, alu, 0, true);
		b = pvr_nir_float_src(c, alu, 1, true);
		pvr_nir_float_put(c, pvr_make_float(PVR_FLOAT_ADD, to, a.reg, PVR_ZERO, b.reg), a, none, b);
		return true;
	case nir_op_fmul:
	case nir_op_ffma:
		/* the second factor cannot be turned round, but then the first one can */
		a = pvr_nir_float_src(c, alu, 0, true);
		b = pvr_nir_float_src(c, alu, 1, true);
		a.neg ^= b.neg;
		d = alu->op == nir_op_ffma ? pvr_nir_float_src(c, alu, 2, true) : none;
		pvr_nir_float_put(c, pvr_make_float(alu->op == nir_op_ffma ? PVR_FLOAT_MAD : PVR_FLOAT_MUL, to, a.reg, b.reg, d.reg), a, b, d);
		return true;
	case nir_op_fmin:
	case nir_op_fmax:
		a = pvr_nir_float_src(c, alu, 0, true);
		b = pvr_nir_float_src(c, alu, 1, true);
		in = alu->op == nir_op_fmin ? pvr_make_float_least(to, a.reg, b.reg) : pvr_make_float_most(to, a.reg, b.reg);
		pvr_nir_float_put(c, in, a, none, b);
		return true;
	case nir_op_fneg:
	case nir_op_fabs:
	case nir_op_fsat:
	case nir_op_ffloor:
		a = pvr_nir_float_src(c, alu, 0, true);
		in = pvr_make_move(to, a.reg);
		in.field[PVR_SAT] = alu->op == nir_op_fsat;
		in.field[PVR_S2_FLOOR] = alu->op == nir_op_ffloor;
		a.neg = alu->op == nir_op_fneg ? !a.neg : a.neg && alu->op != nir_op_fabs;
		a.abs |= alu->op == nir_op_fabs;
		pvr_nir_float_put(c, in, none, none, a);
		return true;
	case nir_op_ffract:
		a = pvr_nir_float_src(c, alu, 0, true);
		pvr_nir_float_put(c, pvr_make_float(PVR_FLOAT_FRACT, to, a.reg, PVR_ZERO, PVR_ZERO), a, none, none);
		return true;
	case nir_op_frcp: pvr_nir_math(c, alu, PVR_MATH_RCP, to); return true;
	case nir_op_frsq: pvr_nir_math(c, alu, PVR_MATH_RSQRT, to); return true;
	case nir_op_flog2: pvr_nir_math(c, alu, PVR_MATH_LOG2, to); return true;
	case nir_op_fexp2: pvr_nir_math(c, alu, PVR_MATH_EXP2, to); return true;
	case nir_op_fsin: pvr_nir_math(c, alu, PVR_MATH_SIN, to); return true;
	case nir_op_fcos: pvr_nir_math(c, alu, PVR_MATH_COS, to); return true;
	default:
		return false;
	}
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
	to = pvr_nir_make(c, &alu->def);
	if (pvr_nir_alu_float(c, alu, to) || pvr_nir_alu_integer(c, alu, to) || pvr_nir_alu_bits(c, alu, to) ||
	    pvr_nir_alu_convert(c, alu, to) || pvr_nir_alu_compare(c, alu, to)) {
		return true;
	}
	return pvr_ir_stop(&c->ir, nir_op_infos[alu->op].name);
}
