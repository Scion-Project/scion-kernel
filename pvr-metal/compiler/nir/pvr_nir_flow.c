/* SPDX-License-Identifier: MIT-0 */
/*
 * Blocks, ifs and loops from NIR. The instances of a task run together, so both sides of an if are gone through, each
 * with the others held up (enum pvr_mask_op), and a loop until none of them is left in it. A branch only saves the way
 * where nobody goes on; it never leads past the instruction that brings instances back.
 */
#include "pvr_nir_select.h"
#include "pvr_select.h"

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

/* a change of levels, and a branch to `none` if nobody goes on then; what follows waits for it */
static void
pvr_nir_levels(struct pvr_nir *c, struct pvr_instruction levels, uint32_t none)
{
	pvr_ir_put(&c->ir, levels);
	pvr_ir_put(&c->ir, none == PVR_IR_NOWHERE ? pvr_make_flow(PVR_FLOW_WAIT) : pvr_make_branch(PVR_BRANCH_IF_NONE, (int32_t)none));
}

/* what comes from here on is a new block, and where an instance gets from the one before */
static void
pvr_nir_on(struct pvr_nir *c)
{
	uint32_t from = c->ir.at, next = pvr_ir_block(&c->ir);

	c->ir.blocks[from].next[0] = next;
	c->ir.at = next;
}

/* out of the loop: a level for each if around this that is in it, two for the loop */
static struct pvr_instruction
pvr_nir_leave(struct pvr_nir *c)
{
	if (c->depth + 2u > PVR_LEVEL_MOST) {
		pvr_ir_stop(&c->ir, "a loop is left from too many ifs inside each other");
		return pvr_make_leave(1);
	}
	return pvr_make_leave(c->depth + 2u);
}

/* false: the rest of the block is never reached */
static bool
pvr_nir_jump(struct pvr_nir *c, const nir_jump_instr *jump)
{
	if (jump->type != nir_jump_break) {
		return pvr_ir_stop(&c->ir, "a jump somewhere else");
	}
	pvr_nir_levels(c, pvr_nir_leave(c), PVR_IR_NOWHERE);
	c->ir.blocks[c->ir.at].next[0] = c->loop_end;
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
		case nir_instr_type_tex: pvr_nir_texture(c, nir_instr_as_tex(instr)); break;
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

/* whether there is nothing else in it than a way out of the loop */
static bool
pvr_nir_only_leaves(struct exec_list *list)
{
	nir_cf_node *node = exec_node_data(nir_cf_node, exec_list_get_head(list), node);
	nir_instr *last;

	if (exec_list_length(list) != 1 || node->type != nir_cf_node_block) {
		return false;
	}
	last = nir_block_last_instr(nir_cf_node_as_block(node));
	return last != NULL && last == nir_block_first_instr(nir_cf_node_as_block(node)) && last->type == nir_instr_type_jump &&
	    nir_instr_as_jump(last)->type == nir_jump_break;
}

static bool
pvr_nir_is_empty(struct exec_list *list)
{
	nir_cf_node *node = exec_node_data(nir_cf_node, exec_list_get_head(list), node);

	return exec_list_length(list) == 1 && node->type == nir_cf_node_block && exec_list_is_empty(&nir_cf_node_as_block(node)->instr_list);
}

/* if (condition) break; */
static bool
pvr_nir_leave_if(struct pvr_nir *c, bool set)
{
	struct pvr_instruction leave = pvr_nir_leave(c);

	leave.field[PVR_ASKS] = 1;
	leave.field[PVR_ASKS_NOT] = !set;
	pvr_nir_levels(c, leave, c->none);
	c->ir.blocks[c->ir.at].next[1] = c->loop_end;
	pvr_nir_on(c);
	return c->ir.wrong == NULL;
}

/* what those do that the levels let through. The ones that get to the end of the list go on at `behind` */
static void
pvr_nir_side(struct pvr_nir *c, struct exec_list *list, uint32_t none, uint32_t behind)
{
	uint32_t was = c->none;

	c->none = none;
	c->depth++;
	if (pvr_nir_list(c, list)) {
		c->ir.blocks[c->ir.at].next[0] = behind;
	}
	c->depth--;
	c->none = was;
}

static bool
pvr_nir_if(struct pvr_nir *c, nir_if *nif)
{
	bool set = pvr_nir_condition(c, nif->condition.ssa), two_sides = !pvr_nir_is_empty(&nif->else_list);
	uint32_t behind, other;

	if (c->loop_end != PVR_IR_NOWHERE && !two_sides && pvr_nir_only_leaves(&nif->then_list)) {
		return pvr_nir_leave_if(c, set);
	}
	if (c->loop_end != PVR_IR_NOWHERE && pvr_nir_only_leaves(&nif->else_list) && pvr_nir_is_empty(&nif->then_list)) {
		return pvr_nir_leave_if(c, !set);
	}
	behind = pvr_ir_later(&c->ir);
	other = two_sides ? pvr_ir_later(&c->ir) : behind;
	pvr_nir_levels(c, pvr_make_levels_if(PVR_MASK_IN, 1, set), other);
	c->ir.blocks[c->ir.at].next[1] = other;
	pvr_nir_on(c);
	pvr_nir_side(c, &nif->then_list, other, behind);
	if (two_sides) {
		pvr_ir_here(&c->ir, other);
		pvr_nir_levels(c, pvr_make_levels(PVR_MASK_ELSE, 1), behind);
		pvr_nir_on(c);
		pvr_nir_side(c, &nif->else_list, behind, behind);
	}
	pvr_ir_here(&c->ir, behind);
	pvr_nir_levels(c, pvr_make_levels(PVR_MASK_OUT, 1), PVR_IR_NOWHERE);
	pvr_nir_on(c);
	return c->ir.wrong == NULL;
}

static bool
pvr_nir_loop(struct pvr_nir *c, nir_loop *loop)
{
	uint32_t was_end = c->loop_end, was_none = c->none, end = pvr_ir_later(&c->ir), behind = pvr_ir_later(&c->ir), start;
	unsigned was_depth = c->depth;

	pvr_nir_levels(c, pvr_make_levels(PVR_MASK_IN, 2), PVR_IR_NOWHERE);
	pvr_nir_on(c);
	start = c->ir.at;
	c->loop_end = behind;
	c->none = end;
	c->depth = 0;
	if (pvr_nir_list(c, &loop->body)) {
		c->ir.blocks[c->ir.at].next[0] = end;
	}
	c->loop_end = was_end;
	c->none = was_none;
	c->depth = was_depth;
	/* those who left are held up until nobody is left to go round again */
	pvr_ir_here(&c->ir, end);
	pvr_ir_put(&c->ir, pvr_make_levels(PVR_MASK_LOOP, 2));
	pvr_ir_put(&c->ir, pvr_make_branch(PVR_BRANCH_IF_SET, (int32_t)start));
	c->ir.blocks[c->ir.at].next[0] = start;
	pvr_ir_here(&c->ir, behind);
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
	c->loop_end = c->none = PVR_IR_NOWHERE;
	if (c->fragment != NULL) {
		pvr_select_fragment_start(c);
	}
	if (exec_list_length(&impl->body) > 1) {
		pvr_nir_levels(c, pvr_make_levels_none(), PVR_IR_NOWHERE);
		pvr_nir_on(c);
	}
	if (pvr_nir_list(c, &impl->body)) {
		pvr_ir_put(&c->ir, pvr_make_flow(PVR_FLOW_END));
	}
	pvr_ir_settle(&c->ir);
}
