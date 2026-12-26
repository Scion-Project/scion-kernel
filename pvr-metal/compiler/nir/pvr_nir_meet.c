/* SPDX-License-Identifier: MIT-0 */
/*
 * Where a group meets, all of it has to come. Metal says so too, but iOS has shaders whose threads leave early,
 *
 *	if (outside) return;  ...  threadgroup_barrier();
 *
 * and Apple's GPU does not wait for those that are gone. This one counts the group's tasks, and a task with nobody inside goes
 * past the meeting: the rest would wait for it until the firmware calls it a hang. So an if with a meeting in it is made two,
 * with the meeting between them where everybody goes:
 *
 *	if (inside) { A; meet; B; }     ->      if (inside) { A; }  meet;  if (inside) { B; }
 */
#include "pvr_nir_lower.h"

#include "nir_builder.h"
#include "nir_control_flow.h"

static bool
pvr_nir_is_meeting(const nir_instr *instr)
{
	return instr->type == nir_instr_type_intrinsic && nir_instr_as_intrinsic(instr)->intrinsic == nir_intrinsic_barrier &&
	    nir_intrinsic_execution_scope(nir_instr_as_intrinsic(instr)) > SCOPE_SUBGROUP;
}

/* which if's side the block is right in. NULL: none's */
static nir_if *
pvr_nir_if_around(nir_block *block)
{
	nir_cf_node *around = block->cf_node.parent;

	return around->type == nir_cf_node_if ? nir_cf_node_as_if(around) : NULL;
}

static bool
pvr_nir_is_in(nir_block *block, struct exec_list *side)
{
	foreach_list_typed(nir_cf_node, node, node, side) {
		if (node == &block->cf_node) {
			return true;
		}
	}
	return false;
}

/* What the ifs hand on goes through registers meanwhile. The other side has nothing to wait for, or meets in its turn: it moves
 * behind this meeting */
static void
pvr_nir_split(nir_builder *b, nir_if *first, nir_instr *meeting)
{
	const bool then = pvr_nir_is_in(meeting->block, &first->then_list);
	struct exec_list *side = then ? &first->then_list : &first->else_list, *across = then ? &first->else_list : &first->then_list;
	nir_def *condition = first->condition.ssa;
	nir_cf_list rest, other;
	nir_if *second;

	nir_lower_phis_to_regs_block(nir_cf_node_as_block(nir_cf_node_next(&first->cf_node)), false);
	nir_cf_extract(&rest, nir_after_instr(meeting), nir_after_cf_list(side));
	nir_cf_extract(&other, nir_before_cf_list(across), nir_after_cf_list(across));
	nir_instr_remove(meeting);
	b->cursor = nir_after_cf_node(&first->cf_node);
	nir_builder_instr_insert(b, meeting);
	second = nir_push_if(b, condition);
	nir_pop_if(b, second);
	nir_cf_reinsert(&rest, nir_before_cf_list(then ? &second->then_list : &second->else_list));
	nir_cf_reinsert(&other, nir_before_cf_list(then ? &second->else_list : &second->then_list));
}

static bool
pvr_nir_split_one(nir_function_impl *impl)
{
	nir_builder b = nir_builder_create(impl);

	nir_foreach_block(block, impl) {
		nir_foreach_instr(instr, block) {
			if (pvr_nir_is_meeting(instr) && pvr_nir_if_around(block) != NULL) {
				pvr_nir_split(&b, pvr_nir_if_around(block), instr);
				return true;
			}
		}
	}
	return false;
}

static bool
pvr_nir_meets_inside(nir_function_impl *impl)
{
	nir_foreach_block(block, impl) {
		nir_foreach_instr(instr, block) {
			if (pvr_nir_is_meeting(instr) && block->cf_node.parent->type != nir_cf_node_function) {
				return true;
			}
		}
	}
	return false;
}

/* a meeting in a loop stays there: whether all of the group go into it, and round as often */
static bool
pvr_nir_all_come(nir_function_impl *impl)
{
	if (!pvr_nir_meets_inside(impl)) {
		return true;
	}
	nir_divergence_analysis_impl(impl, nir_divergence_across_subgroups);
	nir_foreach_block(block, impl) {
		nir_foreach_instr(instr, block) {
			for (nir_cf_node *n = block->cf_node.parent; pvr_nir_is_meeting(instr) && n != NULL; n = n->parent) {
				if ((n->type == nir_cf_node_if && nir_src_is_divergent(&nir_cf_node_as_if(n)->condition)) ||
				    (n->type == nir_cf_node_loop && nir_loop_is_divergent(nir_cf_node_as_loop(n)))) {
					return false;
				}
			}
		}
	}
	return true;
}

const char *
pvr_nir_lower_meetings(nir_shader *nir)
{
	const char *wrong = NULL;

	nir_foreach_function_impl(impl, nir) {
		bool split = false;

		while (pvr_nir_split_one(impl)) {
			split = true;
		}
		if (split) {
			nir_progress(true, impl, nir_metadata_none);
			nir_lower_reg_intrinsics_to_ssa_impl(impl);
			nir_repair_ssa_impl(impl);
		}
		wrong = pvr_nir_all_come(impl) ? wrong : "a group meets in a loop that not all of it go round as often";
	}
	return wrong;
}
