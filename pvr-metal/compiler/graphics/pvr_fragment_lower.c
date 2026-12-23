/* SPDX-License-Identifier: MIT-0 */
/* What a fragment says of itself (pvr_stage.h); its inputs and colours are in files of their own. */
#include "pvr_stage.h"

struct pvr_fragment_own {
	nir_def *depth, *samples;
	bool covered;                   /* it asks which samples the triangle covers */
	const char **wrong;
};

/* the two are taken out: they are given again in the core's order */
static bool
pvr_fragment_take(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	struct pvr_fragment_own *own = data;

	own->covered |= in->intrinsic == nir_intrinsic_load_sample_mask_in;
	if (in->intrinsic != nir_intrinsic_store_output) {
		return false;
	}
	b->cursor = nir_before_instr(&in->instr);
	switch (nir_intrinsic_io_semantics(in).location) {
	case FRAG_RESULT_DEPTH: own->depth = pvr_stage_wide(b, in->src[0].ssa, nir_type_float); break;
	case FRAG_RESULT_SAMPLE_MASK: own->samples = pvr_stage_wide(b, in->src[0].ssa, nir_type_uint); break;
	case FRAG_RESULT_STENCIL: return pvr_stage_stop(own->wrong, "a stencil value of the shader's own");
	default: return false;
	}
	nir_instr_remove(&in->instr);
	return true;
}

static void
pvr_fragment_say(nir_builder *b, nir_def *what, unsigned slot)
{
	nir_store_output(b, what, nir_imm_int(b, 0), .base = 0, .write_mask = 1, .component = 0, .src_type = nir_type_uint32,
	    .io_semantics = { .location = slot, .num_slots = 1 });
}

/* what the core cannot find out before the shader is through: then it is told how deep the fragment is in any case */
static bool
pvr_fragment_late(const struct pvr_fragment_program *program)
{
	return program->stores && !program->early;
}

bool
pvr_fragment_lower(nir_shader *nir, const struct pvr_fragment_state *state, struct pvr_fragment_program *program, const char **wrong)
{
	struct pvr_fragment_own own = { .wrong = wrong };
	nir_variable *gone;
	nir_builder b;

	pvr_stage_begin(nir);
	pvr_fragment_kill(nir, program, &gone);
	NIR_PASS(_, nir, nir_shader_intrinsics_pass, pvr_fragment_take, nir_metadata_control_flow, &own);
	b = nir_builder_at(nir_after_block(pvr_stage_last(nir)));
	if (own.depth == NULL && pvr_fragment_late(program)) {
		own.depth = nir_load_frag_coord_z(&b);
	}
	program->gives_depth = own.depth != NULL;
	program->gives_samples = own.samples != NULL;
	program->gives_result = program->gives_depth || program->gives_samples || program->kills;
	if (program->gives_depth) {
		pvr_fragment_say(&b, own.depth, FRAG_RESULT_DEPTH);
	}
	if (program->gives_samples) {
		pvr_fragment_say(&b, own.samples, FRAG_RESULT_SAMPLE_MASK);
	}
	if (program->gives_result) {
		pvr_fragment_say(&b, nir_b2b32(&b, nir_inot(&b, nir_load_var(&b, gone))), PVR_STAGE_THERE);
	}
	if (*wrong != NULL || !pvr_fragment_inputs(nir, state, program, wrong) || !pvr_fragment_colors(nir, state, program, wrong)) {
		return false;
	}
	/* whether the core says all of them then, or just the one, has not been looked at */
	if (state->samples_log2 != 0 && own.covered && (program->each_sample || program->reads_pixel)) {
		return pvr_stage_stop(wrong, "the samples a triangle covers, asked for once for each sample");
	}
	return true;
}
