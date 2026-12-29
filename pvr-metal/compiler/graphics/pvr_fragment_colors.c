/* SPDX-License-Identifier: MIT-0 */
/* A fragment's colours on the way to its pixel's storage (pvr_storage.h), and what is there read out of it. */
#include "pvr_stage.h"
#include "pvr_storage.h"

#include "nir_format_convert.h"
#include "util/format/u_format.h"

/* pass_flags of a load of the storage's own words */
#define PVR_FETCH_DONE          1u

struct pvr_fragment_targets {
	struct pvr_storage target[PVR_TARGETS_MOST];
	nir_def *color[PVR_TARGETS_MOST];       /* what the shader gives at the end */
	unsigned targets;                       /* how many there are */
	bool of_shader;                         /* a target with only alpha has it in the fourth component, not in the first */
	struct pvr_fragment_program *program;
	const char **wrong;
};

/* -- what is there -- */

/* the storage's words, two at a time */
static nir_def *
pvr_fragment_words(nir_builder *b, const struct pvr_storage *s, unsigned rt)
{
	nir_def *word[4];

	for (unsigned i = 0; i < s->words; i += 2) {
		nir_def *two = nir_load_output(b, 2, 32, nir_imm_int(b, 0), .base = (int)(s->at + i), .dest_type = nir_type_uint32,
		    .io_semantics = { .location = FRAG_RESULT_DATA0 + rt, .num_slots = 1, .fb_fetch_output = true });

		nir_def_instr(two)->pass_flags = PVR_FETCH_DONE;
		word[i] = nir_channel(b, two, 0);
		word[i + 1u] = nir_channel(b, two, 1);
	}
	/* bytes come as four halves */
	return nir_vec(b, word, s->format == PVR_PIXEL_UNORM8 ? 2 : s->words);
}

static nir_def *
pvr_fragment_half(nir_builder *b, nir_def *words, unsigned i)
{
	nir_def *word = nir_channel(b, words, i / 2u);

	return nir_f2f32(b, i % 2u != 0 ? nir_unpack_32_2x16_split_y(b, word) : nir_unpack_32_2x16_split_x(b, word));
}

/* a color out of it. A component the image has not is 0, and alpha 1 */
static nir_def *
pvr_fragment_there(nir_builder *b, const struct pvr_storage *s, unsigned rt)
{
	nir_def *words = pvr_fragment_words(b, s, rt), *part[4];

	if (s->parts == 0) {
		return nir_format_unpack_rgba(b, words, s->blend.format);
	}
	for (unsigned i = 0; i < 4; i++) {
		bool has = i < 3 ? i < util_format_get_nr_components(s->blend.format) : util_format_has_alpha(s->blend.format);

		part[i] = has ? pvr_fragment_half(b, words, i) : nir_imm_float(b, i < 3 ? 0.0f : 1.0f);
	}
	return nir_vec4(b, part[0], part[1], part[2], part[3]);
}

static bool
pvr_fragment_fetch(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	struct pvr_fragment_targets *all = data;
	unsigned rt;
	nir_def *is, *none;

	if (in->intrinsic != nir_intrinsic_load_output || in->instr.pass_flags == PVR_FETCH_DONE) {
		return false;
	}
	rt = nir_intrinsic_io_semantics(in).location - FRAG_RESULT_DATA0;
	if (rt >= PVR_TARGETS_MOST || !nir_src_is_const(in->src[0]) || nir_src_as_uint(in->src[0]) != 0) {
		return pvr_stage_stop(all->wrong, "something read out of the pixel that is not a colour");
	}
	/* the core is asked for its turn once, on the way that all fragments go */
	b->cursor = in->instr.block == nir_impl_last_block(b->impl) ? nir_before_instr(&in->instr) : nir_before_impl(b->impl);
	none = nir_imm_int(b, 0);
	is = all->target[rt].words != 0 ? pvr_fragment_there(b, &all->target[rt], rt) : nir_vec4(b, none, none, none, none);
	if (all->of_shader && all->target[rt].alpha) {
		is = nir_vec4(b, none, none, none, nir_channel(b, is, 0));
	}
	is = nir_channels(b, is, nir_component_mask(in->def.num_components) << nir_intrinsic_component(in));
	is = nir_convert_to_bit_size(b, is, nir_alu_type_get_base_type(nir_intrinsic_dest_type(in)), in->def.bit_size);
	nir_def_replace(&in->def, is);
	all->program->reads_pixel = true;
	return true;
}

/* -- what goes there -- */

/* a target with only alpha: its fourth component is the red one from here on */
static bool
pvr_fragment_alpha(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	const struct pvr_fragment_targets *all = data;
	unsigned rt = in->intrinsic == nir_intrinsic_store_output ? nir_intrinsic_io_semantics(in).location - FRAG_RESULT_DATA0 : PVR_TARGETS_MOST;
	nir_def *one;

	if (rt >= PVR_TARGETS_MOST || !all->target[rt].alpha) {
		return false;
	}
	b->cursor = nir_before_instr(&in->instr);
	one = nir_channel(b, nir_pad_vector(b, in->src[0].ssa, 4), 3);
	nir_src_rewrite(&in->src[0], nir_vec4(b, one, one, one, one));
	in->num_components = 4;
	nir_intrinsic_set_write_mask(in, 0xf);
	return true;
}

/* the blending the core has no way to; a second colour is only for that, and gone behind it */
static void
pvr_fragment_blend(nir_shader *nir, const struct pvr_fragment_targets *all)
{
	nir_lower_blend_options options = { 0 };

	for (unsigned i = 0; i < PVR_TARGETS_MOST; i++) {
		if (all->target[i].how == PVR_STORES_MIXED) {
			options.rt[i] = all->target[i].blend;
		} else {
			options.rt[i].format = PIPE_FORMAT_NONE;
		}
	}
	NIR_PASS(_, nir, nir_lower_blend, &options);
}

static bool
pvr_fragment_collect(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	struct pvr_fragment_targets *all = data;
	unsigned rt = in->intrinsic == nir_intrinsic_store_output ? nir_intrinsic_io_semantics(in).location - FRAG_RESULT_DATA0 : PVR_TARGETS_MOST;
	nir_def *part[4];

	if (rt >= PVR_TARGETS_MOST) {
		return false;
	}
	if (in->instr.block != nir_impl_last_block(b->impl) || !nir_src_is_const(in->src[1]) || nir_src_as_uint(in->src[1]) != 0) {
		return pvr_stage_stop(all->wrong, "a colour that is not stored at the end");
	}
	b->cursor = nir_before_instr(&in->instr);
	for (unsigned i = 0; i < 4; i++) {
		unsigned from = i - nir_intrinsic_component(in);

		part[i] = all->color[rt] != NULL ? nir_channel(b, all->color[rt], i) : nir_imm_int(b, 0);
		if (from < in->num_components && (nir_intrinsic_write_mask(in) >> from & 1u) != 0) {
			part[i] = pvr_stage_wide(b, nir_channel(b, in->src[0].ssa, from), nir_intrinsic_src_type(in));
		}
	}
	all->color[rt] = nir_vec4(b, part[0], part[1], part[2], part[3]);
	nir_instr_remove(&in->instr);
	return true;
}

/* two halves to a word. What the image has no alpha for is 1 there */
static nir_def *
pvr_fragment_halves(nir_builder *b, const struct pvr_storage *s, nir_def *color)
{
	unsigned parts = s->how == PVR_STORES_BLENDED ? 4 : ALIGN_POT(s->parts, 2);
	nir_def *half[4], *word[2];

	if (s->format == PVR_PIXEL_HALVES && util_format_is_unorm(s->blend.format)) {
		color = nir_fsat(b, color);     /* of bytes the core makes sure itself */
	}
	for (unsigned i = 0; i < parts; i++) {
		bool none = i == 3 && s->how != PVR_STORES_BLENDED && !util_format_has_alpha(s->blend.format);

		half[i] = nir_f2f16(b, none ? nir_imm_float(b, 1.0f) : nir_channel(b, color, i));
	}
	for (unsigned i = 0; i < parts / 2u; i++) {
		word[i] = nir_pack_32_2x16_split(b, half[2 * i], half[2 * i + 1]);
	}
	return nir_vec(b, word, parts / 2u);
}

static void
pvr_fragment_store(nir_builder *b, const struct pvr_storage *s, unsigned rt, nir_def *color)
{
	nir_def *words = s->parts != 0 ? pvr_fragment_halves(b, s, color) : nir_format_pack_rgba(b, s->blend.format, color);

	nir_store_output(b, words, nir_imm_int(b, 0), .base = s->at, .write_mask = nir_component_mask(words->num_components),
	    .component = 0, .src_type = nir_type_uint32, .io_semantics = { .location = FRAG_RESULT_DATA0 + rt, .num_slots = 1 });
}

bool
pvr_fragment_colors(nir_shader *nir, const struct pvr_fragment_state *state, struct pvr_fragment_program *program, const char **wrong)
{
	struct pvr_fragment_targets all = { .program = program, .wrong = wrong, .of_shader = true };
	nir_builder b = nir_builder_create(nir_shader_get_entrypoint(nir));

	for (unsigned i = 0; i < PVR_TARGETS_MOST; i++) {
		if (!pvr_storage_target(&state->target[i], &all.target[i])) {
			return pvr_stage_stop(wrong, "a target whose format nothing can be drawn to");
		}
		all.targets += state->target[i].blend.format != PIPE_FORMAT_NONE;
	}
	nir_shader_clear_pass_flags(nir);
	NIR_PASS(_, nir, nir_shader_intrinsics_pass, pvr_fragment_fetch, nir_metadata_control_flow, &all);
	all.of_shader = false;
	NIR_PASS(_, nir, nir_shader_intrinsics_pass, pvr_fragment_alpha, nir_metadata_control_flow, &all);
	pvr_fragment_blend(nir, &all);
	NIR_PASS(_, nir, nir_shader_intrinsics_pass, pvr_fragment_fetch, nir_metadata_control_flow, &all);
	NIR_PASS(_, nir, nir_shader_intrinsics_pass, pvr_fragment_collect, nir_metadata_control_flow, &all);
	b.cursor = nir_after_block(pvr_stage_last(nir));
	for (unsigned i = 0; i < PVR_TARGETS_MOST && *wrong == NULL; i++) {
		if (all.color[i] != NULL && all.target[i].how != PVR_STORES_NOTHING) {
			pvr_fragment_store(&b, &all.target[i], i, all.color[i]);
			program->targets |= (uint8_t)(1u << i);
		}
		program->through |= state->target[i].blend.format != PIPE_FORMAT_NONE &&
		    (all.color[i] == NULL || all.target[i].how != PVR_STORES_OVER);
		/* each sample has a colour of its own to be blended with. Whether the core does that for all of them when the shader ran
		 * once has not been looked at */
		program->each_sample |= state->samples_log2 != 0 && all.color[i] != NULL && all.target[i].how == PVR_STORES_BLENDED;
	}
	program->through |= all.targets > 1 || program->reads_pixel;    /* several: as the stock driver has it */
	nir_progress(true, b.impl, nir_metadata_control_flow);
	return *wrong == NULL;
}
