/* SPDX-License-Identifier: MIT-0 */
/* What NIR asks for that is neither arithmetic nor memory: registers, who an instance is, barriers. */
#include "pvr_nir_select.h"
#include "pvr_select.h"

/* a group this large runs as one: its instances take turns only where they wait */
#define PVR_GROUP_TOGETHER      128u

/* what a vector takes out of this very register was put aside when the vector was made (pvr_nir_alu_same) */
static void
pvr_nir_store_reg(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	const nir_def *data = in->src[0].ssa;
	struct pvr_register to = c->at[in->src[1].ssa->index][0];
	unsigned each = pvr_nir_words(data);

	for (unsigned i = 0; i < pvr_nir_all_words(data); i++) {
		if ((nir_intrinsic_write_mask(in) >> i / each & 1u) != 0) {
			pvr_nir_move(c, pvr_ir_word(to, i), pvr_nir_word(c, data, i));
		}
	}
}

/* x in input 0; y and z as the halves of input 1 */
static void
pvr_nir_local_id(struct pvr_nir *c, nir_def *def)
{
	struct pvr_register to = pvr_nir_make(c, def);
	struct pvr_register both = pvr_register(PVR_BANK_INPUT, 1);
	struct pvr_instruction in;

	pvr_nir_move(c, to, pvr_register(PVR_BANK_INPUT, 0));
	for (unsigned i = 1; i < def->num_components; i++) {
		in = pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, pvr_ir_word(to, i), both, PVR_ZERO, PVR_ZERO);
		in.field[PVR_S0_TYPE] = PVR_TYPE_U16;
		in.field[PVR_S0_PART] = i - 1;
		pvr_ir_put(&c->ir, in);
	}
	c->program->local_ids = true;
}

void
pvr_nir_new_block(struct pvr_nir *c)
{
	uint32_t next = pvr_ir_block(&c->ir);

	c->ir.blocks[c->ir.at].next[0] = next;
	c->ir.at = next;
}

/*
 * The word of the first instance with the condition set, for all; 0 when there is none (pvr_nir_subgroup.c). It goes
 * through a register the task has one of: a move there by several leaves the first one's.
 */
static void
pvr_nir_from_one(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	struct pvr_register shared = pvr_register(PVR_BANK_LOCAL, 0), to = pvr_nir_make(c, &in->def);
	struct pvr_instruction one = pvr_make_move(shared, pvr_nir_src(c, in->src[0]));

	pvr_ir_put(&c->ir, pvr_make_move(shared, PVR_ZERO));
	one.field[PVR_WHEN] = pvr_nir_condition(c, in->src[1].ssa) ? PVR_IF_SET : PVR_IF_CLEAR;
	pvr_ir_put(&c->ir, one);
	pvr_nir_move(c, to, shared);
}

/* what is in memory now is in order with what comes from here on */
static void
pvr_nir_fence(struct pvr_nir *c)
{
	pvr_nir_new_block(c);
	pvr_ir_put(&c->ir, pvr_make_fence());
}

static void
pvr_nir_barrier(struct pvr_nir *c, const nir_intrinsic_instr *in)
{
	unsigned instances = c->nir->info.workgroup_size[0] * c->nir->info.workgroup_size[1] * c->nir->info.workgroup_size[2];

	if (instances > PVR_GROUP_TOGETHER || c->nir->info.workgroup_size_variable) {
		/* A SIMD-group is in one task. A store that is through may still be on its way to where the other tasks look, so a
		 * fence sees all of them off before the group meets (FreeSilicon's Mesa driver does the same on this core), and
		 * one behind it is for what is loaded then, which is where the vendor's compiler has it */
		if (nir_intrinsic_execution_scope(in) > SCOPE_SUBGROUP) {
			pvr_nir_fence(c);
			pvr_ir_put(&c->ir, pvr_make_flow(PVR_FLOW_GROUP));
			c->program->meets = true;
		}
		pvr_nir_fence(c);
	}
	/* a texel stored gets to where textures look in two steps */
	if ((nir_intrinsic_memory_modes(in) & nir_var_image) != 0) {
		pvr_nir_fence(c);
		pvr_nir_fence(c);
	}
	pvr_nir_new_block(c);
}

void
pvr_nir_from_shared(struct pvr_nir *c, nir_def *def, enum pvr_shared_kind kind, uint32_t index)
{
	struct pvr_register words[NIR_MAX_VEC_COMPONENTS], first = pvr_ir_shared(&c->ir, kind, index, def->num_components);

	for (unsigned i = 0; i < def->num_components; i++) {
		words[i] = pvr_ir_word(first, i);
	}
	pvr_nir_same(c, def, words);
}

/* what an instance of a group is told of it, and does with the others */
static bool
pvr_nir_group(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	switch (in->intrinsic) {
	case nir_intrinsic_load_local_invocation_id:
		pvr_nir_local_id(c, &in->def);
		return true;
	case nir_intrinsic_load_num_workgroups:
		pvr_nir_from_shared(c, &in->def, PVR_SHARED_GROUPS, 0);
		return true;
	case nir_intrinsic_load_push_constant:          /* pvr_nir_lower_grid's, and nobody else's */
		pvr_nir_from_shared(c, &in->def, PVR_SHARED_GRID, 0);
		return true;
	case nir_intrinsic_load_base_workgroup_id:
		pvr_nir_from_shared(c, &in->def, PVR_SHARED_FIRST_GROUP, 0);
		return true;
	case nir_intrinsic_load_base_global_invocation_id:
		pvr_nir_from_shared(c, &in->def, PVR_SHARED_FIRST_INSTANCE, 0);
		return true;
	case nir_intrinsic_load_workgroup_size:
		pvr_nir_from_shared(c, &in->def, PVR_SHARED_GROUP_SIZE, 0);
		return true;
	default:
		return false;
	}
}

/* what only shaders of this kind can ask for */
static bool
pvr_nir_of_stage(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	switch (c->nir->info.stage) {
	case MESA_SHADER_VERTEX: return pvr_select_vertex(c, in);
	case MESA_SHADER_FRAGMENT: return pvr_select_fragment(c, in);
	default: return pvr_nir_group(c, in);
	}
}

bool
pvr_nir_intrinsic(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	struct pvr_register words[NIR_MAX_VEC_COMPONENTS * 2];

	switch (in->intrinsic) {
	case nir_intrinsic_decl_reg:
		if (nir_intrinsic_num_array_elems(in) != 0) {
			return pvr_ir_stop(&c->ir, "an array in registers");
		}
		words[0] = pvr_ir_value(&c->ir, nir_intrinsic_num_components(in) * (nir_intrinsic_bit_size(in) == 64 ? 2u : 1u));
		pvr_nir_same(c, &in->def, words);
		return true;
	case nir_intrinsic_load_reg:
		for (unsigned i = 0; i < pvr_nir_all_words(&in->def); i++) {
			words[i] = pvr_ir_word(c->at[in->src[0].ssa->index][0], i);
		}
		pvr_nir_same(c, &in->def, words);
		return true;
	case nir_intrinsic_store_reg:
		pvr_nir_store_reg(c, in);
		return true;
	case nir_intrinsic_get_ssbo_size:
		pvr_nir_from_shared(c, &in->def, PVR_SHARED_BUFFER_BYTES, (uint32_t)nir_src_as_uint(in->src[0]));
		return true;
	/* handles of what the shader chooses from (pvr_nir_lower_chosen.c) */
	case nir_intrinsic_load_tex_state_pco:
		pvr_nir_from_shared(c, &in->def, PVR_SHARED_TEXTURE, nir_intrinsic_binding(in));
		return true;
	case nir_intrinsic_load_smp_state_pco:
		pvr_nir_from_shared(c, &in->def, PVR_SHARED_SAMPLER, nir_intrinsic_binding(in));
		return true;
	case nir_intrinsic_barrier:
		pvr_nir_barrier(c, in);
		return true;
	case nir_intrinsic_load_subgroup_invocation:
		/* a move has no way to these */
		pvr_ir_put(&c->ir, pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, pvr_nir_make(c, &in->def), PVR_ZERO,
		    pvr_register(PVR_BANK_SPECIAL, PVR_SPECIAL_INSTANCE), PVR_ZERO));
		return true;
	case nir_intrinsic_read_invocation_cond_ir3:
		pvr_nir_from_one(c, in);
		return true;
	default:
		return pvr_nir_of_stage(c, in) || pvr_nir_memory(c, in) || pvr_nir_image(c, in) || pvr_ir_stop(&c->ir, nir_intrinsic_infos[in->intrinsic].name);
	}
}
