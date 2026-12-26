/* SPDX-License-Identifier: MIT-0 */
/* Texture instructions, texels stored and atomics on them. pvr_nir_lower_texture.c has made the rest out of these. */
#include "pvr_nir_lower.h"
#include "pvr_image.h"
#include "pvr_nir_select.h"

#include <assert.h>

/* the row of registers a texture instruction reads (pvr_make_texture): put together word by word */
struct pvr_nir_row {
	struct pvr_register word[PVR_IR_WORDS_MOST];
	unsigned n;
};

static void
pvr_nir_row_add(struct pvr_nir *c, struct pvr_nir_row *row, const nir_def *def, unsigned first, unsigned words)
{
	for (unsigned i = 0; i < words; i++) {
		row->word[row->n++] = pvr_nir_word(c, def, first + i);
	}
}

static struct pvr_register
pvr_nir_row_put(struct pvr_nir *c, const struct pvr_nir_row *row)
{
	struct pvr_register first = row->word[0], at;
	bool good = first.bank == PVR_BANK_VALUE;

	for (unsigned i = 1; i < row->n && good; i++) {
		good = row->word[i].bank == first.bank && row->word[i].index == first.index + i;
	}
	if (good) {
		return first;
	}
	at = pvr_ir_value(&c->ir, row->n);
	for (unsigned i = 0; i < row->n; i++) {
		pvr_nir_move(c, pvr_ir_word(at, i), row->word[i]);
	}
	return at;
}

/* -- looked at -- */

static unsigned
pvr_nir_texture_axes(nir_tex_instr *tex)
{
	switch (tex->sampler_dim) {
	case GLSL_SAMPLER_DIM_1D: return 1;
	case GLSL_SAMPLER_DIM_2D: return 2;
	case GLSL_SAMPLER_DIM_3D: return 3;
	case GLSL_SAMPLER_DIM_CUBE: return tex->op == nir_texop_txf ? 0 : 3;
	/* an array of these nobody has seen */
	case GLSL_SAMPLER_DIM_MS: return tex->op == nir_texop_txf_ms && !tex->is_array ? 2 : 0;
	default: return 0;
	}
}

/* whether it wants texels by their numbers */
static bool
pvr_nir_texture_fetches(const nir_tex_instr *tex)
{
	return tex->op == nir_texop_txf || tex->op == nir_texop_txf_ms;
}

/* x by x and by y, then the next side's */
static void
pvr_nir_texture_gradients(struct pvr_nir *c, struct pvr_nir_row *row, nir_tex_instr *tex, unsigned axes)
{
	for (unsigned i = 0; i < axes; i++) {
		pvr_nir_row_add(c, row, nir_get_tex_src(tex, nir_tex_src_ddx), i, 1);
		pvr_nir_row_add(c, row, nir_get_tex_src(tex, nir_tex_src_ddy), i, 1);
	}
}

/* what a level is said with, if it is not gradients: nothing, one number for everybody, or each its own */
static void
pvr_nir_texture_level(struct pvr_nir *c, struct pvr_nir_row *row, nir_tex_instr *tex, struct pvr_instruction *in)
{
	nir_def *level = nir_get_tex_src(tex, tex->op == nir_texop_txb ? nir_tex_src_bias : nir_tex_src_lod);
	struct pvr_register all = PVR_NOWHERE;

	in->field[PVR_LOD_HOW] = tex->op == nir_texop_tex ? PVR_LOD_OWN : tex->op == nir_texop_txb ? PVR_LOD_BIAS : PVR_LOD_GIVEN;
	if (tex->op == nir_texop_tex) {
		return;
	}
	if (tex->op == nir_texop_txb) {
		in->field[PVR_LOD_EACH] = 1;
		pvr_nir_row_add(c, row, level, 0, 1);
	} else if (level == NULL) {
		all = pvr_ir_shared(&c->ir, PVR_SHARED_NUMBER, 0, 1);
	} else if (nir_src_is_const(nir_src_for_ssa(level))) {
		all = pvr_ir_shared(&c->ir, PVR_SHARED_NUMBER, (uint32_t)nir_src_as_uint(nir_src_for_ssa(level)), 1);
	} else {
		in->field[PVR_LOD_EACH] = 1;
		pvr_nir_row_add(c, row, level, 0, 1);
	}
	in->field[PVR_LOD_BANK] = all.bank;
	in->field[PVR_LOD] = all.index;
}

static struct pvr_register
pvr_nir_texture_source(struct pvr_nir *c, nir_tex_instr *tex, unsigned axes, struct pvr_instruction *in)
{
	const nir_def *compared = nir_get_tex_src(tex, nir_tex_src_comparator), *offsets = nir_get_tex_src(tex, nir_tex_src_backend1);
	const nir_def *sample = nir_get_tex_src(tex, nir_tex_src_ms_index);
	struct pvr_nir_row row = { 0 };

	in->field[PVR_AXES] = axes - 1u;
	in->field[PVR_FETCH] = pvr_nir_texture_fetches(tex);
	in->field[PVR_SAMPLE_NUMBER] = sample != NULL;
	in->field[PVR_OF_FRAGMENT] = c->nir->info.stage == MESA_SHADER_FRAGMENT;
	in->field[PVR_LAYER] = tex->is_array;
	in->field[PVR_COMPARES] = compared != NULL;
	in->field[PVR_OFFSETS] = offsets != NULL;
	pvr_nir_row_add(c, &row, nir_get_tex_src(tex, nir_tex_src_coord), 0, axes + tex->is_array);
	if (sample != NULL) {
		pvr_nir_row_add(c, &row, sample, 0, 1);
	}
	if (compared != NULL) {
		pvr_nir_row_add(c, &row, compared, 0, 1);
	}
	if (tex->op == nir_texop_txd) {
		in->field[PVR_LOD_HOW] = PVR_LOD_GRADIENTS;
		pvr_nir_texture_gradients(c, &row, tex, axes);
	} else {
		pvr_nir_texture_level(c, &row, tex, in);
	}
	if (offsets != NULL) {
		pvr_nir_row_add(c, &row, offsets, 0, 1);
	}
	return pvr_nir_row_put(c, &row);
}

static bool
pvr_nir_texture_fits(struct pvr_nir *c, nir_tex_instr *tex, unsigned axes)
{
	for (unsigned i = 0; i < tex->num_srcs; i++) {
		switch (tex->src[i].src_type) {
		case nir_tex_src_coord:
		case nir_tex_src_comparator:
		case nir_tex_src_ms_index:
		case nir_tex_src_lod:
		case nir_tex_src_bias:
		case nir_tex_src_ddx:
		case nir_tex_src_ddy:
		case nir_tex_src_backend1:
		case nir_tex_src_texture_handle:
		case nir_tex_src_sampler_handle: break;
		default: return pvr_ir_stop(&c->ir, "a way to look at a texture that is not known");
		}
	}
	if ((tex->op == nir_texop_tex || tex->op == nir_texop_txb) && c->nir->info.stage == MESA_SHADER_FRAGMENT) {
		;       /* the only ones with neighbours */
	} else if (tex->op != nir_texop_txl && !pvr_nir_texture_fetches(tex) && tex->op != nir_texop_txd && tex->op != nir_texop_tg4) {
		return pvr_ir_stop(&c->ir, "a question to a texture that is not known");
	}
	if (axes == 0 || tex->is_sparse || tex->def.bit_size != 32 || (tex->op == nir_texop_txf_ms && nir_get_tex_src(tex, nir_tex_src_backend1) != NULL)) {
		return pvr_ir_stop(&c->ir, "a kind of texture that is not known");
	}
	return true;
}

/* the core gives (0, 0), (1, 0), (0, 1), (1, 1); shaders count (0, 1), (1, 1), (1, 0), (0, 0) */
static void
pvr_nir_texture_gathered(struct pvr_nir *c, nir_def *def, struct pvr_register from)
{
	const struct pvr_register words[4] = { pvr_ir_word(from, 2), pvr_ir_word(from, 3), pvr_ir_word(from, 1), from };

	pvr_nir_same(c, def, words);
}

/* a handle: the driver's word for the one with this number, or what the shader has chosen (pvr_nir_lower_chosen.c) */
static struct pvr_register
pvr_nir_texture_handle(struct pvr_nir *c, nir_tex_instr *tex, nir_tex_src_type said, enum pvr_shared_kind kind, uint32_t index)
{
	const nir_def *chosen = nir_get_tex_src(tex, said);

	return chosen != NULL ? pvr_nir_word(c, chosen, 0) : pvr_ir_shared(&c->ir, kind, index, 1);
}

/* the handle of the state that is `states` behind an image's own (PVR_IMAGE_HANDLES) */
static struct pvr_register
pvr_nir_handle_behind(struct pvr_nir *c, struct pvr_register image, struct pvr_register states)
{
	struct pvr_register half = pvr_ir_value(&c->ir, 1), whole = pvr_ir_value(&c->ir, 1);

	static_assert(PVR_IMAGE_HANDLES == 2, "they are added that many times");
	pvr_ir_put(&c->ir, pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, half, states, image, PVR_ZERO));
	pvr_ir_put(&c->ir, pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, whole, states, half, PVR_ZERO));
	return whole;
}

/* the handle for the texels of a cube's level, or of the first: its sides' (PVR_IMAGE_SIDES) */
static struct pvr_register
pvr_nir_handle_sides(struct pvr_nir *c, struct pvr_register image, const nir_def *level)
{
	struct pvr_register sides = pvr_ir_number(&c->ir, PVR_IMAGE_SIDES), states;

	if (level == NULL) {
		return pvr_nir_handle_behind(c, image, sides);
	}
	states = pvr_ir_value(&c->ir, 1);
	pvr_ir_put(&c->ir, pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, states, pvr_nir_word(c, level, 0), sides, PVR_ZERO));
	return pvr_nir_handle_behind(c, image, states);
}

bool
pvr_nir_texture(struct pvr_nir *c, nir_tex_instr *tex)
{
	unsigned axes = pvr_nir_texture_axes(tex), parts = 32u - (unsigned)__builtin_clz(nir_def_components_read(&tex->def) | 1u);
	enum pvr_texture_op op = tex->op == nir_texop_tg4 ? PVR_TEXTURE_GATHER : PVR_TEXTURE_SAMPLE;
	struct pvr_register to, words[4], image, sampler;
	struct pvr_instruction in;

	if (!pvr_nir_texture_fits(c, tex, axes)) {
		return false;
	}
	sampler = pvr_nir_texture_fetches(tex) ? pvr_ir_shared(&c->ir, PVR_SHARED_SAMPLER_FETCH, 0, 1) :
	    pvr_nir_texture_handle(c, tex, nir_tex_src_sampler_handle, PVR_SHARED_SAMPLER, tex->sampler_index);
	image = pvr_nir_texture_handle(c, tex, nir_tex_src_texture_handle, PVR_SHARED_TEXTURE, tex->texture_index);
	in = pvr_make_texture(op, PVR_NOWHERE, PVR_NOWHERE,
	    (tex->backend_flags & PVR_TEXTURE_SIDES) != 0 ? pvr_nir_handle_sides(c, image, NULL) : image, sampler);
	to = pvr_nir_texture_source(c, tex, axes, &in);
	in.field[PVR_SRC_BANK] = to.bank;
	in.field[PVR_SRC] = to.index;
	/* what nobody looks at is not made; there is room for it all the same if the def is a register's */
	to = op == PVR_TEXTURE_GATHER ? pvr_ir_value(&c->ir, 4) : pvr_ir_value(&c->ir, parts);
	in.field[PVR_DST_BANK] = to.bank;
	in.field[PVR_DST] = to.index;
	in.field[PVR_PARTS] = op == PVR_TEXTURE_GATHER ? tex->component : parts - 1u;
	in.field[PVR_AS_FLOAT] = nir_alu_type_get_base_type(tex->dest_type) == nir_type_float;
	in.field[PVR_COHERENT] = (tex->backend_flags & PVR_TEXTURE_SHARED) != 0;
	pvr_ir_put(&c->ir, in);
	if (op == PVR_TEXTURE_GATHER) {
		pvr_nir_texture_gathered(c, &tex->def, to);
	} else {
		for (unsigned i = 0; i < tex->def.num_components; i++) {
			words[i] = i < parts ? pvr_ir_word(to, i) : PVR_ZERO;
		}
		pvr_nir_same(c, &tex->def, words);
	}
	return true;
}

/* -- stored to -- */

/* where a texel is, and the condition set when it is not in the image. `level`: the same for all of a task, or NULL: 0 */
static struct pvr_nir_place
pvr_nir_texel(struct pvr_nir *c, nir_intrinsic_instr *in, const nir_def *level)
{
	enum glsl_sampler_dim dim = nir_intrinsic_image_dim(in);
	const bool cube = dim == GLSL_SAMPLER_DIM_CUBE, deep = dim == GLSL_SAMPLER_DIM_3D, flat = dim == GLSL_SAMPLER_DIM_2D || cube;
	const bool array = nir_intrinsic_image_array(in) || cube;
	struct pvr_nir_place place = { pvr_ir_value(&c->ir, 2), PVR_NOWHERE, true };
	struct pvr_nir_row row = { 0 };
	struct pvr_register image;

	if (!nir_src_is_const(in->src[0]) || (!flat && !deep && dim != GLSL_SAMPLER_DIM_1D)) {
		pvr_ir_stop(&c->ir, "a kind of image that is not known");
		return place;
	}
	image = pvr_ir_shared(&c->ir, PVR_SHARED_TEXTURE, (uint32_t)nir_src_as_uint(in->src[0]), 1);
	if (cube) {
		image = pvr_nir_handle_sides(c, image, level);
	} else if (level != NULL) {
		image = pvr_nir_handle_behind(c, image, pvr_nir_word(c, level, 0));
	}
	pvr_nir_row_add(c, &row, in->src[1].ssa, 0, (deep ? 3u : flat ? 2u : 1u) + array);
	pvr_ir_put(&c->ir, pvr_make_texel(1u | (uint32_t)(flat || deep) << 1 | (uint32_t)(deep || array) << 2, place.address,
	    pvr_nir_row_put(c, &row), image));
	return place;
}

static bool
pvr_nir_store_texel(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	struct pvr_register packed = pvr_ir_value(&c->ir, 4);
	struct pvr_nir_row color = { 0 };
	struct pvr_nir_place at;
	struct pvr_instruction store;

	if (nir_src_bit_size(in->src[3]) != 32 || nir_src_num_components(in->src[3]) != 4) {
		return pvr_ir_stop(&c->ir, "a texel that is not four numbers of 32 bits");
	}
	at = pvr_nir_texel(c, in, nir_src_is_const(in->src[4]) && nir_src_as_uint(in->src[4]) == 0 ? NULL : in->src[4].ssa);
	if (c->ir.wrong != NULL) {
		return false;
	}
	pvr_nir_row_add(c, &color, in->src[3].ssa, 0, 4);
	pvr_ir_put(&c->ir, pvr_make_pack(packed, pvr_nir_row_put(c, &color),
	    pvr_ir_shared(&c->ir, PVR_SHARED_TEXTURE_PACK, (uint32_t)nir_src_as_uint(in->src[0]), 2)));
	store = pvr_make_store_texel(packed, at.address);
	store.field[PVR_WHEN] = PVR_IF_CLEAR;
	store.field[PVR_COHERENT] = (nir_intrinsic_access(in) & ACCESS_COHERENT) != 0;
	pvr_ir_put(&c->ir, store);
	return true;
}

/* the driver's words for an image */
static bool
pvr_nir_image_word(struct pvr_nir *c, nir_intrinsic_instr *in, enum pvr_shared_kind kind, unsigned first, unsigned have)
{
	struct pvr_register words[4], all;

	if (!nir_src_is_const(in->src[0]) || first + in->def.num_components != have) {
		return pvr_ir_stop(&c->ir, "a question to an image that is not known");
	}
	all = pvr_ir_shared(&c->ir, kind, (uint32_t)nir_src_as_uint(in->src[0]), have);
	for (unsigned i = 0; i < in->def.num_components; i++) {
		words[i] = pvr_ir_word(all, first + i);
	}
	pvr_nir_same(c, &in->def, words);
	return true;
}

bool
pvr_nir_image(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	struct pvr_nir_place at;

	switch (in->intrinsic) {
	case nir_intrinsic_image_store: return pvr_nir_store_texel(c, in);
	case nir_intrinsic_image_atomic:
	case nir_intrinsic_image_atomic_swap:
		at = pvr_nir_texel(c, in, NULL);
		return c->ir.wrong == NULL && pvr_nir_atomic(c, in, at, 3, in->intrinsic == nir_intrinsic_image_atomic_swap);
	case nir_intrinsic_image_size: return pvr_nir_image_word(c, in, PVR_SHARED_TEXTURE_SIZE, 0, 4);
	case nir_intrinsic_image_format: return pvr_nir_image_word(c, in, PVR_SHARED_TEXTURE_PACK, 1, 2);
	default: return false;
	}
}
