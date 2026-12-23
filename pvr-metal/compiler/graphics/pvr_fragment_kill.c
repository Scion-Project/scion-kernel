/* SPDX-License-Identifier: MIT-0 */
/*
 * Fragments that a shader gives up. The core is told at the end; until then such a one goes on, since its neighbours need
 * it for their slopes, but it must not store anything any more.
 */
#include "pvr_stage.h"

struct pvr_fragment_gone {
	nir_variable *gone;
	struct pvr_fragment_program *program;
};

static bool
pvr_fragment_stores(nir_shader *nir)
{
	nir_foreach_function_impl(impl, nir) {
		nir_foreach_block(block, impl) {
			nir_foreach_instr(instr, block) {
				if (instr->type == nir_instr_type_intrinsic && nir_intrinsic_writes_external_memory(nir_instr_as_intrinsic(instr))) {
					return true;
				}
			}
		}
	}
	return false;
}

static bool
pvr_fragment_give_up(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	struct pvr_fragment_gone *all = data;
	nir_def *gone;

	b->cursor = nir_before_instr(&in->instr);
	switch (in->intrinsic) {
	case nir_intrinsic_demote:
	case nir_intrinsic_terminate:
		nir_store_var(b, all->gone, nir_imm_true(b), 1);
		break;
	case nir_intrinsic_demote_if:
	case nir_intrinsic_terminate_if:
		nir_store_var(b, all->gone, nir_ior(b, nir_load_var(b, all->gone), in->src[0].ssa), 1);
		break;
	case nir_intrinsic_is_helper_invocation:
		gone = nir_ior(b, nir_load_var(b, all->gone), nir_load_helper_invocation(b, 1));
		nir_def_replace(&in->def, gone);
		return true;
	default:
		return false;
	}
	all->program->kills = true;
	nir_instr_remove(&in->instr);
	return true;
}

void
pvr_fragment_kill(nir_shader *nir, struct pvr_fragment_program *program, nir_variable **gone)
{
	nir_function_impl *impl = nir_shader_get_entrypoint(nir);
	struct pvr_fragment_gone all = { nir_local_variable_create(impl, glsl_bool_type(), "gone"), program };
	nir_builder b = nir_builder_at(nir_before_impl(impl));

	program->stores = pvr_fragment_stores(nir);
	program->early = nir->info.fs.early_fragment_tests;
	if (program->stores) {
		NIR_PASS(_, nir, nir_lower_helper_writes, true);
		NIR_PASS(_, nir, nir_lower_undef_to_zero, NULL);      /* what an atomic gives to one that must not do it */
	}
	NIR_PASS(_, nir, nir_shader_intrinsics_pass, pvr_fragment_give_up, nir_metadata_control_flow, &all);
	b.cursor = nir_before_impl(impl);
	nir_store_var(&b, all.gone, nir_imm_false(&b), 1);
	*gone = all.gone;
}
