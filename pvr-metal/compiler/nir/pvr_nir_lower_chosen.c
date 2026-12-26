/* SPDX-License-Identifier: MIT-0 */
/*
 * A texture or a sampler that is chosen when the shader runs: a texture_offset or a sampler_offset, which the front end makes of
 * an array the application gave by value, of one in an argument buffer, and of a `select` or a phi of two (tools/mesa/air/
 * air_choice.c).
 *
 * An instruction takes the handle of a texture out of any register, but one for all instances of a task: FreeSilicon's Mesa
 * driver found that for images (github.com/freesilicon/mesa, pull request 199). So each handle that any instance wants gets a
 * turn, and the shader goes round once where all want the same. The instances of a turn are not whole quads, which is why the
 * gradients are worked out before (pvr_texture_least).
 */
#include "pvr_nir_lower.h"

#include "nir_builder.h"

/* which of them it can be */
struct pvr_chosen {
	BITSET_DECLARE(any, PVR_TEXTURES_MOST);
	struct set *seen;
	unsigned all;           /* what the shader has: it can be any of these where nobody says */
};

static void
pvr_chosen_add(struct pvr_chosen *chosen, nir_def *which, int more)
{
	nir_alu_instr *alu = nir_def_as_alu_or_null(which);

	if (nir_src_is_const(nir_src_for_ssa(which))) {
		int64_t index = nir_src_as_int(nir_src_for_ssa(which)) + more;

		if (index >= 0 && index < (int64_t)PVR_TEXTURES_MOST) {
			BITSET_SET(chosen->any, (unsigned)index);
		}
	} else if (_mesa_set_search(chosen->seen, which) != NULL) {
		;
	} else if (alu != NULL && alu->op == nir_op_bcsel) {
		pvr_chosen_add(chosen, alu->src[1].src.ssa, more);
		pvr_chosen_add(chosen, alu->src[2].src.ssa, more);
	} else if (alu != NULL && alu->op == nir_op_iadd && nir_src_is_const(alu->src[1].src)) {
		pvr_chosen_add(chosen, alu->src[0].src.ssa, more + (int)nir_src_as_int(alu->src[1].src));
	} else if (nir_def_instr(which)->type == nir_instr_type_phi && more == 0) {
		_mesa_set_add(chosen->seen, which);
		nir_foreach_phi_src(src, nir_def_as_phi(which)) {
			pvr_chosen_add(chosen, src->src.ssa, more);
		}
	} else {
		BITSET_SET_COUNT(chosen->any, 0, chosen->all);
	}
}

/* what `word` says of the one that is chosen */
nir_def *
pvr_chosen_word(nir_builder *b, nir_def *which, unsigned all, pvr_chosen_say *word)
{
	struct pvr_chosen chosen = { .all = MIN2(all, PVR_TEXTURES_MOST) };
	nir_def *answer = NULL;
	unsigned i;

	if (nir_src_is_const(nir_src_for_ssa(which))) {
		return word(b, nir_src_as_uint(nir_src_for_ssa(which)));
	}
	chosen.seen = _mesa_pointer_set_create(NULL);
	pvr_chosen_add(&chosen, which, 0);
	_mesa_set_destroy(chosen.seen, NULL);
	BITSET_FOREACH_SET(i, chosen.any, PVR_TEXTURES_MOST) {
		answer = answer == NULL ? word(b, i) : nir_bcsel(b, nir_ieq_imm(b, which, i), word(b, i), answer);
	}
	return answer != NULL ? answer : word(b, 0);
}

nir_def *
pvr_texture_which(nir_builder *b, nir_tex_instr *tex)
{
	nir_def *more = nir_get_tex_src(tex, nir_tex_src_texture_offset);

	return more != NULL ? nir_iadd_imm(b, more, tex->texture_index) : nir_imm_int(b, tex->texture_index);
}

bool
pvr_texture_is_chosen(nir_tex_instr *tex)
{
	return nir_get_tex_src(tex, nir_tex_src_texture_offset) != NULL || nir_get_tex_src(tex, nir_tex_src_sampler_offset) != NULL;
}

static nir_def *
pvr_chosen_texture(nir_builder *b, unsigned index)
{
	return nir_load_tex_state_pco(b, 1, nir_imm_int(b, 0), .binding = index);
}

static nir_def *
pvr_chosen_sampler(nir_builder *b, unsigned index)
{
	return nir_load_smp_state_pco(b, 1, nir_imm_int(b, 0), .binding = index);
}

/* the handle of the first instance that is still here, and whether this one wants the same */
static nir_def *
pvr_chosen_turn(nir_builder *b, nir_tex_instr *tex, nir_tex_src_type said, nir_def *handle, nir_def *mine)
{
	nir_def *turn = nir_read_invocation_cond_ir3(b, 32, handle, nir_imm_true(b)), *same = nir_ieq(b, turn, handle);

	nir_tex_instr_add_src(tex, said, turn);
	return mine != NULL ? nir_iand(b, mine, same) : same;
}

void
pvr_texture_turns(nir_builder *b, nir_tex_instr *tex)
{
	nir_def *texture = nir_get_tex_src(tex, nir_tex_src_texture_offset), *sampler, *mine = NULL;

	texture = texture != NULL ? pvr_chosen_word(b, pvr_texture_which(b, tex), b->shader->info.num_textures, pvr_chosen_texture) : NULL;
	nir_steal_tex_src(tex, nir_tex_src_texture_offset);
	sampler = nir_steal_tex_src(tex, nir_tex_src_sampler_offset);
	if (sampler != NULL && !nir_tex_instr_need_sampler(tex)) {
		sampler = NULL;
	}
	if (sampler != NULL) {
		sampler = pvr_chosen_word(b, nir_iadd_imm(b, sampler, tex->sampler_index), PVR_SAMPLERS_MOST, pvr_chosen_sampler);
	}
	if (texture == NULL && sampler == NULL) {
		return;
	}
	nir_push_loop(b);
	mine = texture != NULL ? pvr_chosen_turn(b, tex, nir_tex_src_texture_handle, texture, mine) : mine;
	mine = sampler != NULL ? pvr_chosen_turn(b, tex, nir_tex_src_sampler_handle, sampler, mine) : mine;
	nir_push_if(b, mine);
	nir_instr_remove(&tex->instr);
	nir_builder_instr_insert(b, &tex->instr);
	nir_jump(b, nir_jump_break);
	nir_pop_if(b, NULL);
	nir_pop_loop(b, NULL);
}
