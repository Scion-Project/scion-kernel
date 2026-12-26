/* SPDX-License-Identifier: MIT-0 */
#include "pvr_nir_lower.h"
#include "pvr_nir.h"

#include "nir_builder.h"

const nir_shader_compiler_options pvr_nir_options = {
	.lower_fdiv = true,
	.float_mul_add16 = nir_float_muladd_support_has_ffma | nir_float_muladd_support_fuse,
	.float_mul_add32 = nir_float_muladd_support_has_ffma | nir_float_muladd_support_fuse,
	.lower_flrp16 = true,
	.lower_flrp32 = true,
	.lower_fpow = true,
	.lower_fsqrt = true,
	.lower_fmod = true,
	.lower_fsign = true,
	.lower_fceil = true,
	.lower_ftrunc = true,
	.lower_fround_even = true,
	.lower_scmp = true,
	.lower_fdph = true,
	.lower_isign = true,
	.lower_ifind_msb = true,
	.lower_uadd_carry = true,
	.lower_usub_borrow = true,
	.lower_uadd_sat = true,
	.lower_usub_sat = true,
	.lower_iadd_sat = true,
	.lower_hadd = true,
	.lower_bitfield_insert = true,
	.lower_bitfield_extract = true,
	.lower_bitfield_extract8 = true,
	.lower_bitfield_extract16 = true,
	.has_bfe = true,
	.lower_insert_byte = true,
	.lower_insert_word = true,
	.lower_pack_half_2x16 = true,
	.lower_unpack_half_2x16 = true,
	.lower_pack_unorm_2x16 = true,
	.lower_pack_snorm_2x16 = true,
	.lower_pack_unorm_4x8 = true,
	.lower_pack_snorm_4x8 = true,
	.lower_unpack_unorm_2x16 = true,
	.lower_unpack_snorm_2x16 = true,
	.lower_unpack_unorm_4x8 = true,
	.lower_unpack_snorm_4x8 = true,
	.lower_pack_split = false,
	.lower_mul_2x32_64 = true,
	.lower_cs_local_index_to_id = true,
	.lower_to_scalar = true,
	.lower_int64_options = ~(nir_lower_int64_options)0,
	.lower_doubles_options = ~(nir_lower_doubles_options)0,
	.max_unroll_iterations = 32,
};

/* arithmetic on bytes and halves is done on whole registers. Conversions stay: they are what gets there and back */
static unsigned
pvr_nir_width(const nir_instr *instr, void *data)
{
	const nir_alu_instr *alu;

	(void)data;
	if (instr->type != nir_instr_type_alu) {
		return 0;
	}
	alu = nir_instr_as_alu(instr);
	if (nir_op_infos[alu->op].is_conversion || nir_op_is_vec_or_mov(alu->op)) {
		return 0;
	}
	switch (alu->op) {
	case nir_op_pack_32_2x16_split:
	case nir_op_unpack_32_2x16_split_x:
	case nir_op_unpack_32_2x16_split_y:
	case nir_op_pack_32_2x16:
	case nir_op_unpack_32_2x16:
	case nir_op_pack_32_4x8:
	case nir_op_unpack_32_4x8:
	case nir_op_pack_64_4x16:
	case nir_op_unpack_64_4x16:
		return 0;
	default:
		break;
	}
	/* a comparison is as wide as what it compares */
	if (alu->def.bit_size == 8 || alu->def.bit_size == 16 || (alu->def.bit_size == 1 && nir_op_infos[alu->op].num_inputs != 0 &&
	    (nir_src_bit_size(alu->src[0].src) == 8 || nir_src_bit_size(alu->src[0].src) == 16))) {
		return 32;
	}
	return 0;
}

/* how many zeros a number starts with: the core counts from the other end, and says -1 where there is no bit at all */
static bool
pvr_nir_zeros_in_front(nir_builder *b, nir_alu_instr *alu, void *data)
{
	(void)data;
	if (alu->op != nir_op_uclz) {
		return false;
	}
	b->cursor = nir_before_instr(&alu->instr);
	nir_def_replace(&alu->def, nir_isub_imm(b, 31, nir_ufind_msb(b, nir_ssa_for_alu_src(b, alu, 0))));
	return true;
}

/* The core counts the groups of one list from 0, and all groups in it are as big as each other. A grid with smaller ones at its end is
 * several lists, each told where it begins */
static bool
pvr_nir_lower_place(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	nir_def *place, *first;

	(void)data;
	b->cursor = nir_after_instr(&in->instr);
	if (in->intrinsic == nir_intrinsic_load_workgroup_id) {
		place = &in->def;
		first = nir_load_base_workgroup_id(b, 32);
	} else if (in->intrinsic == nir_intrinsic_load_global_invocation_id) {
		place = nir_iadd(b, nir_imul(b, nir_load_workgroup_id(b), nir_load_workgroup_size(b)), nir_load_local_invocation_id(b));
		first = nir_load_base_global_invocation_id(b, 32);
	} else {
		return false;
	}
	place = nir_iadd(b, place, first);
	nir_def_rewrite_uses_after(&in->def, place);
	return true;
}

/* How many threads the grid has: a number the command list gives, which NIR has a name for whose sameness for all threads its analysis
 * knows (pvr_nir_meet.c asks it, and it stops the program at the other name). */
static bool
pvr_nir_lower_grid(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	(void)data;
	if (in->intrinsic != nir_intrinsic_load_global_size) {
		return false;
	}
	b->cursor = nir_before_instr(&in->instr);
	nir_def_replace(&in->def, nir_load_push_constant(b, in->def.num_components, 32, nir_imm_int(b, 0), .base = 0, .range = 12));
	return true;
}

/* words where the address allows it, else halves and bytes one at a time */
static nir_mem_access_size_align
pvr_nir_access(nir_intrinsic_op op, uint8_t bytes, uint8_t bit_size, uint32_t align_mul, uint32_t align_offset, bool offset_is_const,
    enum gl_access_qualifier access, const void *data)
{
	uint32_t align = nir_combined_align(align_mul, align_offset);

	/* the next word of an instance is not the next one in scratch */
	if (op == nir_intrinsic_load_scratch || op == nir_intrinsic_store_scratch) {
		bytes = MIN2(bytes, 4);
	}
	(void)bit_size;
	(void)offset_is_const;
	(void)access;
	(void)data;
	if (align >= 4 && bytes >= 4) {
		return (nir_mem_access_size_align){ .num_components = (uint8_t)MIN2(bytes / 4, 4), .bit_size = 32, .align = 4,
		    .shift = nir_mem_access_shift_method_scalar };
	}
	if (align >= 2 && bytes >= 2) {
		return (nir_mem_access_size_align){ .num_components = 1, .bit_size = 16, .align = 2, .shift = nir_mem_access_shift_method_scalar };
	}
	return (nir_mem_access_size_align){ .num_components = 1, .bit_size = 8, .align = 1, .shift = nir_mem_access_shift_method_scalar };
}

static void
pvr_nir_simplify(nir_shader *nir)
{
	bool progress;

	do {
		progress = false;
		NIR_PASS(progress, nir, nir_lower_alu_to_scalar, NULL, NULL);
		NIR_PASS(progress, nir, nir_lower_phis_to_scalar, NULL, NULL);
		NIR_PASS(progress, nir, nir_opt_copy_prop);
		NIR_PASS(progress, nir, nir_opt_remove_phis);
		NIR_PASS(progress, nir, nir_opt_dce);
		NIR_PASS(progress, nir, nir_opt_dead_cf);
		NIR_PASS(progress, nir, nir_opt_cse);
		NIR_PASS(progress, nir, nir_opt_algebraic);
		NIR_PASS(progress, nir, nir_opt_constant_folding);
	} while (progress);
}

const char *
pvr_nir_lower(nir_shader *nir)
{
	const nir_lower_mem_access_bit_sizes_options access = {
		.callback = pvr_nir_access,
		.modes = nir_var_mem_ssbo | nir_var_mem_ubo | nir_var_mem_global | nir_var_mem_constant | nir_var_mem_shared |
		    nir_var_function_temp,
	};
	const nir_lower_idiv_options divisions = { .allow_fp16 = false };
	const char *wrong;

	NIR_PASS(_, nir, nir_lower_continue_constructs);
	NIR_PASS(_, nir, nir_lower_halt_to_return);
	NIR_PASS(_, nir, nir_lower_returns);
	NIR_PASS(_, nir, nir_lower_vars_to_ssa);
	NIR_PASS(_, nir, pvr_nir_keep_halves);
	NIR_PASS(_, nir, nir_shader_intrinsics_pass, pvr_nir_lower_grid, nir_metadata_control_flow, NULL);
	wrong = pvr_nir_lower_meetings(nir);
	NIR_PASS(_, nir, pvr_nir_lower_numbers);
	pvr_nir_lower_textures(nir);
	if (nir->info.stage == MESA_SHADER_COMPUTE) {
		NIR_PASS(_, nir, pvr_nir_lower_simd);
	}
	NIR_PASS(_, nir, nir_lower_vars_to_ssa);
	pvr_nir_lower_arrays(nir);
	NIR_PASS(_, nir, nir_lower_system_values);
	NIR_PASS(_, nir, nir_shader_intrinsics_pass, pvr_nir_lower_place, nir_metadata_control_flow, NULL);
	NIR_PASS(_, nir, nir_lower_compute_system_values, NULL);
	NIR_PASS(_, nir, pvr_nir_lower_align);
	NIR_PASS(_, nir, nir_lower_mem_access_bit_sizes, &access);
	pvr_nir_lower_scratch(nir);
	pvr_nir_simplify(nir);
	NIR_PASS(_, nir, nir_shader_alu_pass, pvr_nir_zeros_in_front, nir_metadata_control_flow, NULL);
	NIR_PASS(_, nir, nir_lower_flrp, 16 | 32, false);
	NIR_PASS(_, nir, nir_lower_int64);
	NIR_PASS(_, nir, nir_lower_bit_size, pvr_nir_width, NULL);
	NIR_PASS(_, nir, pvr_nir_keep_halves);
	NIR_PASS(_, nir, nir_lower_idiv, &divisions);
	pvr_nir_simplify(nir);
	NIR_PASS(_, nir, nir_lower_int64);
	NIR_PASS(_, nir, nir_opt_algebraic_late);
	pvr_nir_simplify(nir);
	NIR_PASS(_, nir, nir_lower_pack);
	NIR_PASS(_, nir, nir_lower_alu_to_scalar, NULL, NULL);
	NIR_PASS(_, nir, pvr_nir_lower_convert);        /* last: what simplifies makes one of two again */
	NIR_PASS(_, nir, nir_lower_bool_to_int32);
	NIR_PASS(_, nir, nir_opt_copy_prop);
	NIR_PASS(_, nir, nir_opt_dce);
	nir_index_ssa_defs(nir_shader_get_entrypoint(nir));
	NIR_PASS(_, nir, nir_convert_from_ssa, true, false);
	NIR_PASS(_, nir, nir_trivialize_registers);
	nir_foreach_function_impl(impl, nir) {
		nir_index_ssa_defs(impl);
		nir_index_blocks(impl);
	}
	return wrong;
}
