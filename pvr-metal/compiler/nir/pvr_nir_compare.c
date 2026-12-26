/* SPDX-License-Identifier: MIT-0 */
/*
 * Comparisons. NIR's booleans are whole registers here, all bits set for true. Most are read by a choice or a branch
 * right away, and those get the core's condition instead of a register: the comparison is made again where it is read,
 * and the first one goes away when nobody else reads it (compiler/back/pvr_dead.c).
 */
#include "pvr_nir_select.h"

struct pvr_nir_comparison {
	bool of_floats;
	enum pvr_float_compare floats;
	enum pvr_compare numbers;
	enum pvr_type type;
};

static bool
pvr_nir_comparison(nir_op op, struct pvr_nir_comparison *how)
{
	static const struct { nir_op op; struct pvr_nir_comparison how; } list[] = {
		{ nir_op_flt32, { true, PVR_FLOAT_LT, 0, 0 } }, { nir_op_fge32, { true, PVR_FLOAT_GE, 0, 0 } },
		{ nir_op_feq32, { true, PVR_FLOAT_EQ, 0, 0 } }, { nir_op_fneu32, { true, PVR_FLOAT_NE, 0, 0 } },
		{ nir_op_ilt32, { false, 0, PVR_COMPARE_LT, PVR_TYPE_S32 } }, { nir_op_ige32, { false, 0, PVR_COMPARE_GE, PVR_TYPE_S32 } },
		{ nir_op_ult32, { false, 0, PVR_COMPARE_LT, PVR_TYPE_U32 } }, { nir_op_uge32, { false, 0, PVR_COMPARE_GE, PVR_TYPE_U32 } },
		{ nir_op_ieq32, { false, 0, PVR_COMPARE_EQ, PVR_TYPE_U32 } }, { nir_op_ine32, { false, 0, PVR_COMPARE_NE, PVR_TYPE_U32 } },
	};

	for (unsigned i = 0; i < ARRAY_SIZE(list); i++) {
		if (list[i].op == op) {
			*how = list[i].how;
			return true;
		}
	}
	return false;
}

/* the comparison a boolean comes from, if its operands are still what they were where it is read */
static const nir_alu_instr *
pvr_nir_comparison_of(const nir_def *is, struct pvr_nir_comparison *how)
{
	const nir_alu_instr *alu;

	if (!nir_def_is_alu(is)) {
		return NULL;
	}
	alu = nir_def_as_alu((nir_def *)is);
	if (!pvr_nir_comparison(alu->op, how) || pvr_nir_can_change(alu->src[0].src.ssa) || pvr_nir_can_change(alu->src[1].src.ssa)) {
		return NULL;
	}
	return alu;
}

static void
pvr_nir_compare(struct pvr_nir *c, const nir_alu_instr *alu, const struct pvr_nir_comparison *how)
{
	struct pvr_nir_float a, b;
	struct pvr_instruction in;

	if (!how->of_floats) {
		pvr_ir_put(&c->ir, pvr_make_integer_compare(how->numbers, how->type, pvr_nir_alu_src(c, alu, 0), pvr_nir_alu_src(c, alu, 1)));
		return;
	}
	a = pvr_nir_float_src(c, alu, 0);
	b = pvr_nir_float_src(c, alu, 1);
	in = pvr_make_float_compare(how->floats, a.reg, b.reg);
	pvr_ir_put(&c->ir, pvr_nir_float_with(in, a, (struct pvr_nir_float){ .reg = PVR_ZERO, .format = PVR_FORMAT_FLOAT }, b));
}

bool
pvr_nir_condition(struct pvr_nir *c, const nir_def *is)
{
	struct pvr_nir_comparison how;
	const nir_alu_instr *alu = pvr_nir_comparison_of(is, &how);

	if (alu != NULL) {
		pvr_nir_compare(c, alu, &how);
		return true;
	}
	pvr_ir_put(&c->ir, pvr_make_integer_compare(PVR_COMPARE_ZERO, PVR_TYPE_U32, pvr_nir_word(c, is, 0), PVR_ZERO));
	return false;
}

/* `to` becomes `yes` or `no` by how two numbers compare */
static void
pvr_nir_choose(struct pvr_nir *c, const nir_alu_instr *alu, const struct pvr_nir_comparison *how, struct pvr_register to,
    struct pvr_register yes, struct pvr_register no)
{
	if (how->of_floats) {
		pvr_nir_compare(c, alu, how);
		pvr_ir_put(&c->ir, pvr_make_choice(to, yes, no));
		return;
	}
	pvr_ir_put(&c->ir, pvr_make_integer_choice(how->numbers, how->type, to, pvr_nir_alu_src(c, alu, 0), pvr_nir_alu_src(c, alu, 1), yes, no));
}

/* the least or the most of two: the comparison's own operands are the choice */
static bool
pvr_nir_extreme(struct pvr_nir *c, const nir_alu_instr *alu, struct pvr_register to)
{
	bool least = alu->op == nir_op_imin || alu->op == nir_op_umin, with_sign = alu->op == nir_op_imin || alu->op == nir_op_imax;
	struct pvr_register a = pvr_nir_alu_src(c, alu, 0), b = pvr_nir_alu_src(c, alu, 1);

	pvr_ir_put(&c->ir, pvr_make_integer_choice(least ? PVR_COMPARE_LT : PVR_COMPARE_GT, with_sign ? PVR_TYPE_S32 : PVR_TYPE_U32, to, a, b, a, b));
	return true;
}

bool
pvr_nir_alu_compare(struct pvr_nir *c, nir_alu_instr *alu, struct pvr_register to)
{
	const struct pvr_nir_comparison is_zero = { .numbers = PVR_COMPARE_ZERO, .type = PVR_TYPE_U32 };
	struct pvr_register yes, no;
	struct pvr_nir_comparison how;
	const nir_alu_instr *of;

	if (pvr_nir_comparison(alu->op, &how)) {
		pvr_nir_choose(c, alu, &how, to, pvr_ir_number(&c->ir, UINT32_MAX), PVR_ZERO);
		return true;
	}
	switch (alu->op) {
	case nir_op_b32csel:
		yes = pvr_nir_alu_src(c, alu, 1);
		no = pvr_nir_alu_src(c, alu, 2);
		of = pvr_nir_comparison_of(alu->src[0].src.ssa, &how);
		if (of != NULL) {
			pvr_nir_choose(c, of, &how, to, yes, no);
		} else {
			pvr_ir_put(&c->ir, pvr_make_integer_choice(is_zero.numbers, is_zero.type, to, pvr_nir_alu_src(c, alu, 0), PVR_ZERO, no, yes));
		}
		return true;
	case nir_op_imin:
	case nir_op_imax:
	case nir_op_umin:
	case nir_op_umax:
		return pvr_nir_extreme(c, alu, to);
	default:
		return false;
	}
}
