/* SPDX-License-Identifier: MIT-0 */
/*
 * Arrays of a shader's own. A short one that is indexed by a number known only at run time becomes a choice among
 * registers, one that is not indexed so is only registers, and the rest goes to scratch (ir/pvr_scratch.h).
 */
#include "pvr_nir_lower.h"
#include "pvr_scratch.h"

#include "nir_builder.h"

#define PVR_ARRAY_CHOICE        8u      /* elements a choice is made among */

/* a byte of the instance's own to where it is: its words are PVR_SCRATCH_APART from each other */
static bool
pvr_nir_scratch_apart(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	nir_src *offset;
	nir_def *words, *bytes;
	unsigned bits;

	(void)data;
	if (in->intrinsic == nir_intrinsic_load_scratch) {
		offset = &in->src[0];
		bits = in->def.bit_size;
	} else if (in->intrinsic == nir_intrinsic_store_scratch) {
		offset = &in->src[1];
		bits = in->src[0].ssa->bit_size;
	} else {
		return false;
	}
	b->cursor = nir_before_instr(&in->instr);
	words = nir_imul_imm(b, nir_iand_imm(b, offset->ssa, ~3u), PVR_SCRATCH_APART / 4u);
	bytes = bits < 32 ? nir_iand_imm(b, offset->ssa, 3) : nir_imm_int(b, 0);
	nir_src_rewrite(offset, nir_iadd(b, words, bytes));
	return true;
}

void
pvr_nir_lower_arrays(nir_shader *nir)
{
	NIR_PASS(_, nir, nir_lower_scratch_to_var);
	NIR_PASS(_, nir, nir_lower_indirect_derefs_to_if_else_trees, nir_var_function_temp, PVR_ARRAY_CHOICE);
	NIR_PASS(_, nir, nir_opt_constant_folding);
	NIR_PASS(_, nir, nir_lower_vars_to_ssa);
	NIR_PASS(_, nir, nir_opt_dce);
	NIR_PASS(_, nir, nir_remove_dead_variables, nir_var_function_temp, NULL);
	NIR_PASS(_, nir, nir_lower_vars_to_explicit_types, nir_var_function_temp, glsl_get_natural_size_align_bytes);
	NIR_PASS(_, nir, nir_lower_explicit_io, nir_var_function_temp, nir_address_format_32bit_offset);
}

void
pvr_nir_lower_scratch(nir_shader *nir)
{
	NIR_PASS(_, nir, nir_shader_intrinsics_pass, pvr_nir_scratch_apart, nir_metadata_control_flow, NULL);
}
