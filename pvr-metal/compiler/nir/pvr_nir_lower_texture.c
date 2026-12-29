/* SPDX-License-Identifier: MIT-0 */
/*
 * Textures and images made what the core has instructions for (pvr_nir_texture.c): everything 32 bits wide, levels given,
 * an image read as a texture is, offsets in one word (nir_tex_src_backend1), sizes out of what the driver says.
 *
 * What stays as it was is something there is no instruction for: the shader is stopped there.
 */
#include "pvr_nir_lower.h"
#include "pvr_nir.h"

#include "nir_builder.h"
#include "nir_format_convert.h"

struct pvr_texture_use {
	BITSET_DECLARE(read, PVR_TEXTURES_MOST);
	BITSET_DECLARE(written, PVR_TEXTURES_MOST);
};

static nir_def *
pvr_texture_wide(nir_builder *b, nir_def *def, nir_alu_type type)
{
	return def->bit_size == 32 ? def : nir_convert_to_bit_size(b, def, nir_alu_type_get_base_type(type), 32);
}

/* a result the shader wants 16 bits wide: made with 32 and made narrow behind that */
static void
pvr_texture_narrow(nir_builder *b, nir_def *def, nir_alu_type type)
{
	nir_def *narrow;
	unsigned bits = def->bit_size;

	if (bits == 32) {
		return;
	}
	def->bit_size = 32;
	b->cursor = nir_after_def(def);
	narrow = nir_convert_to_bit_size(b, def, nir_alu_type_get_base_type(type), bits);
	nir_def_rewrite_uses_after(def, narrow);
}

/* -- sizes -- */

static bool
pvr_texture_is_flat(enum glsl_sampler_dim dim)
{
	return dim == GLSL_SAMPLER_DIM_2D || dim == GLSL_SAMPLER_DIM_CUBE;
}

/* the driver's words (PVR_SHARED_TEXTURE_SIZE): width, height, depth or how many layers, levels */
static nir_def *
pvr_texture_size_of(nir_builder *b, unsigned index)
{
	return nir_image_size(b, 4, 32, nir_imm_int(b, index), nir_imm_int(b, 0), .image_dim = GLSL_SAMPLER_DIM_2D, .image_array = true);
}

static nir_def *
pvr_texture_size_words(nir_builder *b, nir_def *which)
{
	return pvr_chosen_word(b, which, b->shader->info.num_textures, pvr_texture_size_of);
}

static nir_def *
pvr_texture_size(nir_builder *b, nir_def *which, nir_def *level, enum glsl_sampler_dim dim, bool array)
{
	unsigned axes = dim == GLSL_SAMPLER_DIM_3D ? 3 : pvr_texture_is_flat(dim) ? 2 : 1;
	nir_def *words = pvr_texture_size_words(b, which), *part[4];

	for (unsigned i = 0; i < axes; i++) {
		part[i] = nir_umax_imm(b, nir_ushr(b, nir_channel(b, words, i), level), 1);
	}
	if (array) {
		part[axes++] = nir_channel(b, words, 2);
	}
	return nir_vec(b, part, axes);
}

/* -- texture buffers -- */

/*
 * The core has no such thing: the driver makes an image of one, PVR_TEXTURE_BUFFER_ROW texels wide and as many rows high
 * as it takes, and says how many texels there are for its width. What is behind the last of them is made a texel no image
 * has, so that nothing reads or writes the rest of the last row.
 */
static nir_def *
pvr_buffer_place(nir_builder *b, nir_def *which, nir_def *texel)
{
	nir_def *there;

	texel = pvr_texture_wide(b, nir_channel(b, texel, 0), nir_type_uint);
	there = nir_ult(b, texel, nir_channel(b, pvr_texture_size_words(b, which), 0));
	texel = nir_bcsel(b, there, texel, nir_imm_int(b, -1));
	return nir_vec2(b, nir_umod_imm(b, texel, PVR_TEXTURE_BUFFER_ROW), nir_udiv_imm(b, texel, PVR_TEXTURE_BUFFER_ROW));
}

static bool
pvr_buffer_texture(nir_builder *b, nir_tex_instr *tex)
{
	nir_def *which = nir_imm_int(b, tex->texture_index), *place;

	if (tex->op == nir_texop_txs) {
		place = nir_channel(b, pvr_texture_size_words(b, which), 0);
		nir_def_replace(&tex->def, nir_u2uN(b, place, tex->def.bit_size));
		return true;
	}
	if (tex->op != nir_texop_txf) {
		return false;
	}
	place = nir_steal_tex_src(tex, nir_tex_src_coord);
	nir_steal_tex_src(tex, nir_tex_src_lod);
	nir_tex_instr_add_src(tex, nir_tex_src_coord, pvr_buffer_place(b, which, place));
	nir_tex_instr_add_src(tex, nir_tex_src_lod, nir_imm_int(b, 0));
	tex->coord_components = 2;
	tex->sampler_dim = GLSL_SAMPLER_DIM_2D;
	return true;
}

static bool
pvr_buffer_image(nir_builder *b, nir_intrinsic_instr *in)
{
	switch (in->intrinsic) {
	case nir_intrinsic_image_size:
		nir_def_replace(&in->def, nir_channel(b, pvr_texture_size_words(b, in->src[0].ssa), 0));
		return true;
	case nir_intrinsic_image_load:
	case nir_intrinsic_image_store:
	case nir_intrinsic_image_atomic:
	case nir_intrinsic_image_atomic_swap:
		nir_src_rewrite(&in->src[1], nir_pad_vec4(b, pvr_buffer_place(b, in->src[0].ssa, in->src[1].ssa)));
		nir_intrinsic_set_image_dim(in, GLSL_SAMPLER_DIM_2D);
		return true;
	default:
		return false;
	}
}

static bool
pvr_buffer_one(nir_builder *b, nir_instr *instr, void *data)
{
	(void)data;
	b->cursor = nir_before_instr(instr);
	if (instr->type == nir_instr_type_tex) {
		return !pvr_texture_is_chosen(nir_instr_as_tex(instr)) && nir_instr_as_tex(instr)->sampler_dim == GLSL_SAMPLER_DIM_BUF && pvr_buffer_texture(b, nir_instr_as_tex(instr));
	}
	return instr->type == nir_instr_type_intrinsic && nir_intrinsic_has_image_dim(nir_instr_as_intrinsic(instr)) &&
	    nir_intrinsic_image_dim(nir_instr_as_intrinsic(instr)) == GLSL_SAMPLER_DIM_BUF && pvr_buffer_image(b, nir_instr_as_intrinsic(instr));
}

/* -- textures -- */

/* six bits a side: what the core adds to a place by itself */
static void
pvr_texture_offsets(nir_builder *b, nir_tex_instr *tex)
{
	nir_def *offset = nir_steal_tex_src(tex, nir_tex_src_offset), *word = NULL;

	if (offset == NULL) {
		return;
	}
	offset = pvr_texture_wide(b, offset, nir_type_int);
	for (unsigned i = 0; i < offset->num_components; i++) {
		nir_def *part = nir_ishl_imm(b, nir_iand_imm(b, nir_channel(b, offset, i), 0x3f), 6 * i);

		word = word != NULL ? nir_ior(b, word, part) : part;
	}
	nir_tex_instr_add_src(tex, nir_tex_src_backend1, word);
}

/* a level the shader names. Without neighbours to tell one by it is 0, and what the call adds to it */
static void
pvr_texture_level(nir_builder *b, nir_tex_instr *tex)
{
	nir_def *bias = nir_steal_tex_src(tex, nir_tex_src_bias), *level = nir_steal_tex_src(tex, nir_tex_src_lod);
	nir_def *least = nir_steal_tex_src(tex, nir_tex_src_min_lod);

	level = level != NULL ? level : bias != NULL ? bias : nir_imm_float(b, 0.0f);
	level = pvr_texture_wide(b, level, nir_type_float);
	level = least != NULL ? nir_fmax(b, level, pvr_texture_wide(b, least, nir_type_float)) : level;
	nir_tex_instr_add_src(tex, nir_tex_src_lod, level);
	tex->op = nir_texop_txl;
}

/* A texel by its number is only looked for in a level that is there: the core has a mistake otherwise, one FreeSilicon's Mesa
 * driver knows as 74247 and guards against the same way. Metal does not say what such a texel is; Apple's GPU says 0, and so do we */
static void
pvr_texture_level_there(nir_builder *b, nir_tex_instr *tex)
{
	int at = nir_tex_instr_src_index(tex, nir_tex_src_lod);
	nir_def *level, *there, *texel;

	if (at < 0 || (nir_src_is_const(tex->src[at].src) && nir_src_as_uint(tex->src[at].src) == 0)) {
		return;
	}
	level = pvr_texture_wide(b, tex->src[at].src.ssa, nir_type_uint);
	there = nir_ult(b, level, nir_channel(b, pvr_texture_size_words(b, pvr_texture_which(b, tex)), 3));
	nir_src_rewrite(&tex->src[at].src, nir_bcsel(b, there, level, nir_imm_int(b, 0)));
	b->cursor = nir_after_instr(&tex->instr);
	texel = nir_bcsel(b, there, &tex->def, nir_imm_zero(b, tex->def.num_components, tex->def.bit_size));
	nir_def_rewrite_uses_after(&tex->def, texel);
	b->cursor = nir_before_instr(&tex->instr);
}

/* a texel of a cube, x, y and the side: of an array of all the sides there are */
static void
pvr_texture_sides(nir_tex_instr *tex)
{
	if (tex->sampler_dim == GLSL_SAMPLER_DIM_CUBE) {
		tex->sampler_dim = GLSL_SAMPLER_DIM_2D;
		tex->is_array = true;
		tex->backend_flags |= PVR_TEXTURE_SIDES;
	}
}

/* a fragment's own level, but no lower than another one: with gradients nir_lower_tex can do that. And that of a texture that is
 * chosen, which not all of a quad look at together (pvr_nir_lower_chosen.c) */
static bool
pvr_texture_least(nir_builder *b, nir_tex_instr *tex, void *data)
{
	nir_def *coord, *bias, *x, *y;

	(void)data;
	if ((tex->op != nir_texop_tex && tex->op != nir_texop_txb) ||
	    (nir_tex_instr_src_index(tex, nir_tex_src_min_lod) < 0 && !pvr_texture_is_chosen(tex))) {
		return false;
	}
	b->cursor = nir_before_instr(&tex->instr);
	bias = nir_steal_tex_src(tex, nir_tex_src_bias);
	coord = pvr_texture_wide(b, nir_get_tex_src(tex, nir_tex_src_coord), nir_type_float);
	coord = nir_trim_vector(b, coord, tex->coord_components - tex->is_array);
	x = nir_ddx(b, coord);
	y = nir_ddy(b, coord);
	if (bias != NULL) {
		bias = nir_fexp2(b, pvr_texture_wide(b, bias, nir_type_float));
		x = nir_fmul(b, x, bias);
		y = nir_fmul(b, y, bias);
	}
	nir_tex_instr_add_src(tex, nir_tex_src_ddx, x);
	nir_tex_instr_add_src(tex, nir_tex_src_ddy, y);
	tex->op = nir_texop_txd;
	return true;
}

static bool
pvr_texture_question(nir_builder *b, nir_tex_instr *tex)
{
	nir_def *which = pvr_texture_which(b, tex), *level = nir_get_tex_src(tex, nir_tex_src_lod), *answer;

	switch (tex->op) {
	case nir_texop_txs:
		level = level != NULL ? pvr_texture_wide(b, level, nir_type_uint) : nir_imm_int(b, 0);
		answer = pvr_texture_size(b, which, level, tex->sampler_dim, tex->is_array);
		break;
	case nir_texop_query_levels:
		answer = nir_channel(b, pvr_texture_size_words(b, which), 3);
		break;
	case nir_texop_texture_samples:
		answer = nir_imm_int(b, 1);
		break;
	default:
		return false;
	}
	nir_def_replace(&tex->def, nir_u2uN(b, answer, tex->def.bit_size));
	return true;
}

static bool
pvr_texture_lower(nir_builder *b, nir_tex_instr *tex)
{
	b->cursor = nir_before_instr(&tex->instr);
	/* how many samples a texel has the driver does not say: it is not told of any that has several (native-metal) */
	if (tex->sampler_dim == GLSL_SAMPLER_DIM_BUF || (tex->sampler_dim == GLSL_SAMPLER_DIM_MS && tex->op != nir_texop_txf_ms)) {
		return false;
	}
	if (nir_tex_instr_is_query(tex)) {
		return pvr_texture_question(b, tex);
	}
	switch (tex->op) {
	case nir_texop_tex:
	case nir_texop_txb:
	case nir_texop_txl:
		/* a fragment has neighbours: the core finds the level */
		if (tex->op == nir_texop_txl || b->shader->info.stage != MESA_SHADER_FRAGMENT) {
			pvr_texture_level(b, tex);
		}
		break;
	case nir_texop_txf:
		pvr_texture_level_there(b, tex);
		pvr_texture_sides(tex);
		break;
	case nir_texop_txd:
	case nir_texop_tg4:
	case nir_texop_txf_ms:
		break;
	default:
		return false;
	}
	pvr_texture_offsets(b, tex);
	for (unsigned i = 0; i < tex->num_srcs; i++) {
		if (tex->src[i].src.ssa->bit_size != 32) {
			nir_src_rewrite(&tex->src[i].src, pvr_texture_wide(b, tex->src[i].src.ssa, nir_tex_instr_src_type(tex, i)));
		}
	}
	pvr_texture_narrow(b, &tex->def, tex->dest_type);
	tex->dest_type = nir_alu_type_get_base_type(tex->dest_type) | 32;
	if (pvr_texture_is_chosen(tex)) {
		b->cursor = nir_before_instr(&tex->instr);
		pvr_texture_turns(b, tex);
	}
	return true;
}

/* -- images -- */

static bool
pvr_image_known(nir_intrinsic_instr *in)
{
	enum glsl_sampler_dim dim = nir_intrinsic_image_dim(in);

	return nir_src_is_const(in->src[0]) && nir_src_as_uint(in->src[0]) < PVR_TEXTURES_MOST &&
	    (dim == GLSL_SAMPLER_DIM_1D || dim == GLSL_SAMPLER_DIM_2D || dim == GLSL_SAMPLER_DIM_3D || dim == GLSL_SAMPLER_DIM_CUBE);
}

static unsigned
pvr_image_axes(nir_intrinsic_instr *in)
{
	enum glsl_sampler_dim dim = nir_intrinsic_image_dim(in);

	/* a cube's third says which side, of all the cubes of an array too */
	if (dim == GLSL_SAMPLER_DIM_3D || dim == GLSL_SAMPLER_DIM_CUBE) {
		return 3;
	}
	return (dim == GLSL_SAMPLER_DIM_2D ? 2 : 1) + nir_intrinsic_image_array(in);
}

/* an image is read as a texture that is not filtered; `shared`: the shader writes it as well */
static bool
pvr_image_load(nir_builder *b, nir_intrinsic_instr *in, bool shared)
{
	nir_alu_type type = nir_alu_type_get_base_type(nir_intrinsic_dest_type(in));
	nir_tex_instr *tex = nir_tex_instr_create(b->shader, 2);
	nir_def *answer;

	tex->op = nir_texop_txf;
	tex->sampler_dim = nir_intrinsic_image_dim(in);
	tex->is_array = nir_intrinsic_image_array(in);
	tex->coord_components = pvr_image_axes(in);
	tex->dest_type = type | 32;
	tex->texture_index = nir_src_as_uint(in->src[0]);
	tex->backend_flags = shared ? PVR_TEXTURE_SHARED : 0;
	pvr_texture_sides(tex);
	tex->src[0] = nir_tex_src_for_ssa(nir_tex_src_coord, nir_trim_vector(b, in->src[1].ssa, tex->coord_components));
	tex->src[1] = nir_tex_src_for_ssa(nir_tex_src_lod, in->src[3].ssa);
	nir_def_init(&tex->instr, &tex->def, 4, 32);
	nir_builder_instr_insert(b, &tex->instr);
	answer = nir_trim_vector(b, &tex->def, in->def.num_components);
	nir_def_replace(&in->def, nir_convert_to_bit_size(b, answer, type, in->def.bit_size));
	return true;
}

/* no conversion the core has makes a texel sRGB: whether it has to be is only known when the image is there */
static nir_def *
pvr_image_srgb(nir_builder *b, nir_intrinsic_instr *in, nir_def *color)
{
	nir_def *is = nir_ine_imm(b, nir_image_format(b, 32, in->src[0].ssa, .image_dim = nir_intrinsic_image_dim(in),
	    .image_array = nir_intrinsic_image_array(in)), 0), *curved;

	nir_push_if(b, is);
	curved = nir_format_linear_to_srgb(b, nir_trim_vector(b, color, 3));
	curved = nir_vec4(b, nir_channel(b, curved, 0), nir_channel(b, curved, 1), nir_channel(b, curved, 2), nir_channel(b, color, 3));
	nir_pop_if(b, NULL);
	return nir_if_phi(b, curved, color);
}

/*
 * A level that is not known now is a handle that is not (pvr_nir_store_texel), and an instruction takes one handle for all
 * instances of a task: each level any of them has gets a turn. FreeSilicon's Mesa driver does the same with images that are
 * chosen instance by instance, and saw it right on a DXT-48-1536 (github.com/freesilicon/mesa, pull request 199).
 */
static void
pvr_image_store_turns(nir_builder *b, nir_intrinsic_instr *in)
{
	nir_def *level = in->src[4].ssa, *there = nir_ult(b, level, nir_channel(b, pvr_texture_size_words(b, in->src[0].ssa), 3)), *turn;

	nir_push_if(b, there);
	nir_push_loop(b);
	turn = nir_read_invocation_cond_ir3(b, 32, level, nir_imm_true(b));
	nir_push_if(b, nir_ieq(b, turn, level));
	nir_instr_remove(&in->instr);
	nir_builder_instr_insert(b, &in->instr);
	nir_src_rewrite(&in->src[4], turn);
	nir_jump(b, nir_jump_break);
	nir_pop_if(b, NULL);
	nir_pop_loop(b, NULL);
	nir_pop_if(b, NULL);
}

static bool
pvr_image_store(nir_builder *b, nir_intrinsic_instr *in, bool shared)
{
	nir_alu_type type = nir_alu_type_get_base_type(nir_intrinsic_src_type(in));
	nir_def *value = nir_pad_vector(b, pvr_texture_wide(b, in->src[3].ssa, type), 4);

	if (type == nir_type_float) {
		value = pvr_image_srgb(b, in, value);
		b->cursor = nir_before_instr(&in->instr);
	}
	nir_src_rewrite(&in->src[3], value);
	nir_intrinsic_set_src_type(in, type | 32);
	nir_intrinsic_set_access(in, nir_intrinsic_access(in) | (shared ? ACCESS_COHERENT : 0));
	if (!nir_src_is_const(in->src[4]) || nir_src_as_uint(in->src[4]) != 0) {
		pvr_image_store_turns(b, in);
	}
	return true;
}

static bool
pvr_image_lower(nir_builder *b, nir_intrinsic_instr *in, const struct pvr_texture_use *use)
{
	nir_def *answer;
	bool shared;

	switch (in->intrinsic) {
	case nir_intrinsic_image_load:
	case nir_intrinsic_image_store:
	case nir_intrinsic_image_size:
	case nir_intrinsic_image_levels:
	case nir_intrinsic_image_samples:
		break;
	default:
		return false;
	}
	/* four words of size are what this makes of a question for it */
	if (!pvr_image_known(in) || (in->intrinsic == nir_intrinsic_image_size && in->def.num_components == 4)) {
		return false;
	}
	b->cursor = nir_before_instr(&in->instr);
	shared = BITSET_TEST(use->read, nir_src_as_uint(in->src[0])) && BITSET_TEST(use->written, nir_src_as_uint(in->src[0]));
	switch (in->intrinsic) {
	case nir_intrinsic_image_load: return pvr_image_load(b, in, shared);
	case nir_intrinsic_image_store: return pvr_image_store(b, in, shared);
	case nir_intrinsic_image_size:
		answer = pvr_texture_size(b, in->src[0].ssa, in->src[1].ssa, nir_intrinsic_image_dim(in), nir_intrinsic_image_array(in));
		break;
	case nir_intrinsic_image_levels: answer = nir_channel(b, pvr_texture_size_words(b, in->src[0].ssa), 3); break;
	default: answer = nir_imm_int(b, 1); break;
	}
	nir_def_replace(&in->def, answer);
	return true;
}

/* -- all of them -- */

static bool
pvr_texture_uses(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	struct pvr_texture_use *use = data;
	bool reads = in->intrinsic == nir_intrinsic_image_load, writes = in->intrinsic == nir_intrinsic_image_store;

	(void)b;
	if (in->intrinsic == nir_intrinsic_image_atomic || in->intrinsic == nir_intrinsic_image_atomic_swap) {
		reads = writes = true;
	}
	if ((reads || writes) && nir_src_is_const(in->src[0]) && nir_src_as_uint(in->src[0]) < PVR_TEXTURES_MOST) {
		if (reads) {
			BITSET_SET(use->read, nir_src_as_uint(in->src[0]));
		}
		if (writes) {
			BITSET_SET(use->written, nir_src_as_uint(in->src[0]));
		}
	}
	return false;
}

static bool
pvr_texture_one(nir_builder *b, nir_instr *instr, void *data)
{
	switch (instr->type) {
	case nir_instr_type_tex: return pvr_texture_lower(b, nir_instr_as_tex(instr));
	case nir_instr_type_intrinsic: return pvr_image_lower(b, nir_instr_as_intrinsic(instr), data);
	default: return false;
	}
}

void
pvr_nir_lower_textures(nir_shader *nir)
{
	/* the core has no gradients of a cube's sides that were measured, and none that stop at a level */
	const nir_lower_tex_options options = {
		.lower_txp = ~0u,
		.lower_txf_offset = true,
		.lower_rect = true,
		.lower_txd_cube_map = true,
		.lower_txd_clamp = true,
		.lower_tg4_offsets = true,
	};
	struct pvr_texture_use use = { 0 };

	if (nir->info.stage == MESA_SHADER_FRAGMENT) {
		NIR_PASS(_, nir, nir_shader_tex_pass, pvr_texture_least, nir_metadata_control_flow, NULL);
	}
	NIR_PASS(_, nir, nir_shader_instructions_pass, pvr_buffer_one, nir_metadata_control_flow, NULL);
	NIR_PASS(_, nir, nir_lower_tex, &options);
	nir_shader_intrinsics_pass(nir, pvr_texture_uses, nir_metadata_all, &use);
	NIR_PASS(_, nir, nir_shader_instructions_pass, pvr_texture_one, nir_metadata_none, &use);
}
