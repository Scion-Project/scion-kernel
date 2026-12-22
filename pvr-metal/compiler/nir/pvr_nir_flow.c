/* SPDX-License-Identifier: MIT-0 */
/* Blocks, branches and loops from NIR. The core lets instances go different ways by itself, so a branch is a branch. */
#include "pvr_nir_select.h"

static void
pvr_nir_constant(struct pvr_nir *c, nir_load_const_instr *load)
{
	struct pvr_register words[NIR_MAX_VEC_COMPONENTS * 2];
	unsigned n = 0;

	for (unsigned i = 0; i < load->def.num_components; i++) {
		uint64_t value = nir_const_value_as_uint(load->value[i], load->def.bit_size);

		words[n++] = pvr_ir_number(&c->ir, (uint32_t)value);
		if (load->def.bit_size == 64) {
			words[n++] = pvr_ir_number(&c->ir, (uint32_t)(value >> 32));
		}
	}
	pvr_nir_same(c, &load->def, words);
}

static void
pvr_nir_undefined(struct pvr_nir *c, nir_undef_instr *undef)
{
	struct pvr_register words[NIR_MAX_VEC_COMPONENTS * 2];

	for (unsigned i = 0; i < pvr_nir_all_words(&undef->def); i++) {
		words[i] = PVR_ZERO;
	}
	pvr_nir_same(c, &undef->def, words);
}

/* false: the rest of the block is never reached */
static bool
pvr_nir_jump(struct pvr_nir *c, const nir_jump_instr *jump)
{
	switch (jump->type) {
	case nir_jump_break: pvr_ir_go(&c->ir, c->loop_end); break;
	case nir_jump_halt:
	case nir_jump_return: pvr_ir_put(&c->ir, pvr_make_flow(PVR_FLOW_END)); break;
	default: pvr_ir_stop(&c->ir, "a jump somewhere else"); break;
	}
	return false;
}

/* whether the block goes on behind its last instruction */
static bool
pvr_nir_block(struct pvr_nir *c, nir_block *block)
{
	nir_foreach_instr(instr, block) {
		switch (instr->type) {
		case nir_instr_type_alu: pvr_nir_alu(c, nir_instr_as_alu(instr)); break;
		case nir_instr_type_intrinsic: pvr_nir_intrinsic(c, nir_instr_as_intrinsic(instr)); break;
		case nir_instr_type_load_const: pvr_nir_constant(c, nir_instr_as_load_const(instr)); break;
		case nir_instr_type_undef: pvr_nir_undefined(c, nir_instr_as_undef(instr)); break;
		case nir_instr_type_jump: return pvr_nir_jump(c, nir_instr_as_jump(instr));
		default: pvr_ir_stop(&c->ir, "an instruction that is not known"); break;
		}
		if (c->ir.wrong != NULL) {
			return false;
		}
	}
	return true;
}

static bool pvr_nir_list(struct pvr_nir *c, struct exec_list *list);

static bool
pvr_nir_if(struct pvr_nir *c, nir_if *nif)
{
	uint32_t then = pvr_ir_block(&c->ir), other = pvr_ir_block(&c->ir), behind = pvr_ir_block(&c->ir);
	bool set = pvr_nir_condition(c, nif->condition.ssa);

	pvr_ir_go_if(&c->ir, !set, other, then);
	c->ir.at = then;
	if (pvr_nir_list(c, &nif->then_list)) {
		pvr_ir_go(&c->ir, behind);
	}
	c->ir.at = other;
	if (pvr_nir_list(c, &nif->else_list)) {
		pvr_ir_go(&c->ir, behind);
	}
	c->ir.at = behind;
	return c->ir.wrong == NULL;
}

static bool
pvr_nir_loop(struct pvr_nir *c, nir_loop *loop)
{
	uint32_t start = pvr_ir_block(&c->ir), was_end = c->loop_end;

	c->loop_end = pvr_ir_block(&c->ir);
	pvr_ir_go(&c->ir, start);
	c->ir.at = start;
	if (pvr_nir_list(c, &loop->body)) {
		pvr_ir_go(&c->ir, start);
	}
	c->ir.at = c->loop_end;
	c->loop_end = was_end;
	return c->ir.wrong == NULL;
}

static bool
pvr_nir_list(struct pvr_nir *c, struct exec_list *list)
{
	foreach_list_typed(nir_cf_node, node, node, list) {
		bool on = false;

		switch (node->type) {
		case nir_cf_node_block: on = pvr_nir_block(c, nir_cf_node_as_block(node)); break;
		case nir_cf_node_if: on = pvr_nir_if(c, nir_cf_node_as_if(node)); break;
		case nir_cf_node_loop: on = pvr_nir_loop(c, nir_cf_node_as_loop(node)); break;
		default: pvr_ir_stop(&c->ir, "a part of a shader that is not known"); break;
		}
		if (!on) {
			return false;
		}
	}
	return true;
}

void
pvr_nir_flow(struct pvr_nir *c, nir_function_impl *impl)
{
	c->ir.at = pvr_ir_block(&c->ir);
	c->loop_end = PVR_IR_NOWHERE;
	if (pvr_nir_list(c, &impl->body)) {
		pvr_ir_put(&c->ir, pvr_make_flow(PVR_FLOW_END));
	}
}
