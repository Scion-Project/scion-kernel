/* SPDX-License-Identifier: MIT-0 */
#include "pvr_stage.h"
#include "pvr_nir_lower.h"

static unsigned
pvr_stage_slots(const struct glsl_type *type, bool bindless)
{
	(void)bindless;
	return glsl_count_vec4_slots(type, false, false);
}

void
pvr_stage_begin(nir_shader *nir)
{
	NIR_PASS(_, nir, nir_lower_halt_to_return);
	NIR_PASS(_, nir, nir_lower_returns);
	NIR_PASS(_, nir, pvr_nir_lower_simd);
	NIR_PASS(_, nir, nir_lower_io_vars_to_temporaries, nir_shader_get_entrypoint(nir), nir_var_shader_out);
	NIR_PASS(_, nir, nir_lower_global_vars_to_local);
	NIR_PASS(_, nir, nir_split_var_copies);
	NIR_PASS(_, nir, nir_lower_var_copies);
	NIR_PASS(_, nir, nir_lower_vars_to_ssa);
	NIR_PASS(_, nir, nir_lower_io, nir_var_shader_in | nir_var_shader_out, pvr_stage_slots, nir_lower_io_use_interpolated_input_intrinsics);
	NIR_PASS(_, nir, nir_lower_system_values);
	NIR_PASS(_, nir, nir_opt_constant_folding);
	NIR_PASS(_, nir, nir_opt_copy_prop);
	NIR_PASS(_, nir, nir_opt_dce);
}

bool
pvr_stage_stop(const char **wrong, const char *why)
{
	*wrong = *wrong == NULL ? why : *wrong;
	return false;
}

nir_def *
pvr_stage_wide(nir_builder *b, nir_def *def, nir_alu_type type)
{
	return def->bit_size == 32 ? def : nir_convert_to_bit_size(b, def, nir_alu_type_get_base_type(type), 32);
}

nir_block *
pvr_stage_last(nir_shader *nir)
{
	return nir_impl_last_block(nir_shader_get_entrypoint(nir));
}
