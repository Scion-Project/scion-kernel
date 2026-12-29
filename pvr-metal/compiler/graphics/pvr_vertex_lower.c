/* SPDX-License-Identifier: MIT-0 */
/* What a vertex reads and gives (pvr_stage.h). */
#include "pvr_stage.h"
#include "pvr_vertex_fetch.h"

#include "util/format/u_format.h"

#define PVR_VERTEX_WORDS_MOST   128u

/* -- attributes -- */

struct pvr_vertex_inputs {
	const struct pvr_vertex_state *state;
	const char **wrong;
};

static bool
pvr_vertex_attribute(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	const struct pvr_vertex_inputs *inputs = data;
	unsigned slot = in->intrinsic == nir_intrinsic_load_input ? nir_intrinsic_io_semantics(in).location : 0;
	const struct pvr_attribute *a;
	nir_def *all;

	if (in->intrinsic != nir_intrinsic_load_input) {
		return false;
	}
	if (slot < VERT_ATTRIB_GENERIC0 || slot - VERT_ATTRIB_GENERIC0 >= PVR_ATTRIBUTES_MOST || !nir_src_is_const(in->src[0]) || nir_src_as_uint(in->src[0]) != 0) {
		return pvr_stage_stop(inputs->wrong, "an attribute that is not known");
	}
	a = &inputs->state->attribute[slot - VERT_ATTRIB_GENERIC0];
	if (a->format == PIPE_FORMAT_NONE || util_format_is_compressed(a->format) || util_format_get_blocksize(a->format) > 16) {
		return pvr_stage_stop(inputs->wrong, "an attribute without a format, or one that is not known");
	}
	b->cursor = nir_before_instr(&in->instr);
	all = pvr_vertex_fetch(b, a);
	all = nir_channels(b, all, nir_component_mask(in->def.num_components) << nir_intrinsic_component(in));
	nir_def_replace(&in->def, nir_convert_to_bit_size(b, all, nir_alu_type_get_base_type(nir_intrinsic_dest_type(in)), in->def.bit_size));
	return true;
}

/* -- outputs -- */

struct pvr_vertex_outputs {
	nir_def *word[NUM_TOTAL_VARYING_SLOTS][4];
	uint8_t parts[NUM_TOTAL_VARYING_SLOTS];
};

static bool
pvr_vertex_collect(nir_builder *b, nir_block *last, struct pvr_vertex_outputs *all, const char **wrong)
{
	nir_foreach_block(block, b->impl) {
		nir_foreach_instr_safe(instr, block) {
			nir_intrinsic_instr *in = instr->type == nir_instr_type_intrinsic ? nir_instr_as_intrinsic(instr) : NULL;
			unsigned slot, first;
			nir_def *wide;

			if (in == NULL || in->intrinsic != nir_intrinsic_store_output) {
				continue;
			}
			slot = nir_intrinsic_io_semantics(in).location;
			first = nir_intrinsic_component(in);
			if (block != last || !nir_src_is_const(in->src[1]) || nir_src_as_uint(in->src[1]) != 0) {
				return pvr_stage_stop(wrong, "an output that is not stored at the end, or chosen at run time");
			}
			b->cursor = nir_before_instr(instr);
			wide = pvr_stage_wide(b, in->src[0].ssa, nir_intrinsic_src_type(in));
			for (unsigned i = 0; i < wide->num_components; i++) {
				if ((nir_intrinsic_write_mask(in) >> i & 1u) != 0) {
					all->word[slot][first + i] = nir_channel(b, wide, i);
					all->parts[slot] = MAX2(all->parts[slot], (uint8_t)(first + i + 1u));
				}
			}
			nir_instr_remove(instr);
		}
	}
	return true;
}

/* the first `parts` words of an output. What the shader does not store is 0 */
static bool
pvr_vertex_put(nir_builder *b, const struct pvr_vertex_outputs *all, unsigned slot, unsigned parts, struct pvr_vertex_program *program,
    const char **wrong)
{
	if (program->n_outputs == PVR_LINKS_MOST || program->words + parts > PVR_VERTEX_WORDS_MOST) {
		return pvr_stage_stop(wrong, "more outputs than there is room for");
	}
	program->output[program->n_outputs++] = (struct pvr_output){ (uint8_t)slot, (uint8_t)parts, (uint8_t)program->words };
	for (unsigned i = 0; i < parts; i++) {
		nir_def *word = all->word[slot][i] != NULL ? all->word[slot][i] : nir_imm_int(b, 0);

		nir_store_output(b, word, nir_imm_int(b, 0), .base = (int)program->words++, .write_mask = 1, .component = 0,
		    .src_type = nir_type_uint32, .io_semantics = (nir_io_semantics){ .location = slot, .num_slots = 1 });
	}
	return true;
}

static bool
pvr_vertex_slot(nir_builder *b, struct pvr_vertex_outputs *all, unsigned slot, struct pvr_vertex_program *program, const char **wrong)
{
	unsigned parts = slot == VARYING_SLOT_POS ? PVR_POSITION_WORDS : all->parts[slot];

	all->parts[slot] = 0;
	return parts == 0 || pvr_vertex_put(b, all, slot, parts, program, wrong);
}

/* what a fragment shader reads, and in the order the core has for it: it is only told how many words of each kind */
static bool
pvr_vertex_link(nir_builder *b, struct pvr_vertex_outputs *all, const struct pvr_fragment_program *to, struct pvr_vertex_program *program,
    const char **wrong)
{
	const struct { enum pvr_input_kind kind; uint8_t *words; } order[] = {
		{ PVR_INPUT_SMOOTH, &program->smooth }, { PVR_INPUT_FLAT, &program->flat }, { PVR_INPUT_LINEAR, &program->linear }
	};

	for (unsigned k = 0; k < ARRAY_SIZE(order); k++) {
		for (unsigned i = 0; i < to->n_inputs; i++) {
			if (to->input[i].kind != order[k].kind) {
				continue;
			}
			if (!pvr_vertex_put(b, all, to->input[i].slot, to->input[i].parts, program, wrong)) {
				return false;
			}
			*order[k].words += to->input[i].parts;
		}
	}
	for (unsigned slot = VARYING_SLOT_VAR0; slot < NUM_TOTAL_VARYING_SLOTS; slot++) {
		all->parts[slot] = 0;
	}
	return true;
}

static bool
pvr_vertex_give(nir_shader *nir, const struct pvr_fragment_program *to, struct pvr_vertex_program *program, const char **wrong)
{
	static const uint8_t behind[] = { VARYING_SLOT_PSIZ, VARYING_SLOT_VIEWPORT, VARYING_SLOT_LAYER, VARYING_SLOT_CLIP_DIST0, VARYING_SLOT_CLIP_DIST1 };
	nir_builder b = nir_builder_create(nir_shader_get_entrypoint(nir));
	nir_block *last = pvr_stage_last(nir);
	struct pvr_vertex_outputs all = { 0 };
	bool good = pvr_vertex_collect(&b, last, &all, wrong);

	b.cursor = nir_after_block(last);
	good = good && pvr_vertex_slot(&b, &all, VARYING_SLOT_POS, program, wrong);
	good = good && (to == NULL || pvr_vertex_link(&b, &all, to, program, wrong));
	program->gives_size = all.parts[VARYING_SLOT_PSIZ] != 0;
	program->gives_viewport = all.parts[VARYING_SLOT_VIEWPORT] != 0;
	program->gives_layer = all.parts[VARYING_SLOT_LAYER] != 0;
	program->clips = (uint8_t)((1u << all.parts[VARYING_SLOT_CLIP_DIST0]) - 1u) | (uint8_t)(((1u << all.parts[VARYING_SLOT_CLIP_DIST1]) - 1u) << 4);
	for (unsigned slot = VARYING_SLOT_VAR0; slot < NUM_TOTAL_VARYING_SLOTS && good; slot++) {
		good = pvr_vertex_slot(&b, &all, slot, program, wrong);
	}
	for (unsigned i = 0; i < ARRAY_SIZE(behind) && good; i++) {
		good = pvr_vertex_slot(&b, &all, behind[i], program, wrong);
	}
	all.parts[VARYING_SLOT_POS] = 0;
	for (unsigned slot = 0; slot < NUM_TOTAL_VARYING_SLOTS && good; slot++) {
		good = all.parts[slot] == 0 || pvr_stage_stop(wrong, "an output of a vertex that is not known");
	}
	return nir_progress(true, b.impl, nir_metadata_control_flow) && good;
}

bool
pvr_vertex_lower(nir_shader *nir, const struct pvr_vertex_state *state, struct pvr_vertex_program *program, const char **wrong)
{
	struct pvr_vertex_inputs inputs = { state, wrong };

	pvr_stage_begin(nir);
	NIR_PASS(_, nir, nir_shader_intrinsics_pass, pvr_vertex_attribute, nir_metadata_control_flow, &inputs);
	return *wrong == NULL && pvr_vertex_give(nir, state->fragment, program, wrong);
}
