/* SPDX-License-Identifier: MIT-0 */
#include "pvr_select.h"
#include "pvr_make_graphics.h"
#include "pvr_stage.h"
#include "pvr_storage.h"

/* the core's turns are asked for once, each by the first who needs it: until then others at this pixel go on */
static void
pvr_select_order(struct pvr_nir *c, enum pvr_order what)
{
	if ((c->ordered >> what & 1u) != 0) {
		return;
	}
	c->ordered |= 1u << what;
	pvr_ir_put(&c->ir, pvr_make_order(what));
	pvr_nir_new_block(c);
}

/* -- inputs -- */

static void
pvr_select_varying(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	nir_intrinsic_instr *where = nir_def_as_intrinsic(in->src[0].ssa);
	bool over = nir_intrinsic_interp_mode(where) != INTERP_MODE_NOPERSPECTIVE;
	struct pvr_instruction varying = pvr_make_varying(in->def.num_components, pvr_nir_make(c, &in->def), (uint32_t)nir_intrinsic_base(in),
	    over ? PVR_PERSPECTIVE_ONE : PVR_PERSPECTIVE_NONE, 0);

	varying.field[PVR_PLACE] = where->intrinsic == nir_intrinsic_load_barycentric_sample ? PVR_PLACE_SAMPLE :
	    where->intrinsic == nir_intrinsic_load_barycentric_centroid ? PVR_PLACE_CENTROID : PVR_PLACE_MIDDLE;
	pvr_ir_put(&c->ir, varying);
}

static void
pvr_select_plane(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	enum pvr_plane plane = nir_intrinsic_io_semantics(in).location == VARYING_SLOT_PRIMITIVE_ID ? PVR_PLANE_X : PVR_PLANE_AT;
	struct pvr_register to = pvr_nir_make(c, &in->def);

	for (unsigned i = 0; i < in->def.num_components; i++) {
		pvr_ir_put(&c->ir, pvr_make_plane(pvr_ir_word(to, i), (uint32_t)nir_intrinsic_base(in) + i, plane));
	}
}

/* what NIR calls deltas: the value where the tile starts, its slope by y and the one by x */
static void
pvr_select_slopes(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	static const enum pvr_plane planes[] = { PVR_PLANE_AT, PVR_PLANE_Y, PVR_PLANE_X };
	struct pvr_register to = pvr_nir_make(c, &in->def);

	for (unsigned i = 0; i < in->def.num_components; i++) {
		pvr_ir_put(&c->ir, pvr_make_plane(pvr_ir_word(to, i), (uint32_t)nir_intrinsic_base(in), planes[i]));
	}
}

/* whether a special register is 0, or with `not` whether it is anything else */
static void
pvr_select_is_zero(struct pvr_nir *c, nir_def *def, uint32_t from, bool not)
{
	struct pvr_register yes = pvr_ir_number(&c->ir, UINT32_MAX);

	pvr_ir_put(&c->ir, pvr_make_integer_choice(PVR_COMPARE_ZERO, PVR_TYPE_U32, pvr_nir_make(c, def),
	    pvr_register(PVR_BANK_SPECIAL, from), PVR_ZERO, not ? PVR_ZERO : yes, not ? yes : PVR_ZERO));
}

static void
pvr_select_special(struct pvr_nir *c, nir_def *def, uint32_t from)
{
	/* a move has no way to these */
	pvr_ir_put(&c->ir, pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, pvr_nir_make(c, def), PVR_ZERO,
	    pvr_register(PVR_BANK_SPECIAL, from), PVR_ZERO));
}

static void
pvr_select_slope(struct pvr_nir *c, nir_intrinsic_instr *in, enum pvr_float_op way)
{
	struct pvr_register to = pvr_nir_make(c, &in->def);

	for (unsigned i = 0; i < in->def.num_components; i++) {
		pvr_ir_put(&c->ir, pvr_make_slope(way, pvr_ir_word(to, i), pvr_nir_word(c, in->src[0].ssa, i)));
	}
}

/* -- what a fragment gives -- */

static void
pvr_select_there(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	const struct pvr_fragment_program *program = &c->program->fragment;
	bool set;

	/* a condition is not kept from one block to the next */
	pvr_select_order(c, PVR_ORDER_RESULT);
	set = pvr_nir_condition(c, in->src[0].ssa);
	pvr_ir_put(&c->ir, pvr_make_fragment(set, program->gives_depth ? c->depth_given : PVR_NOWHERE,
	    program->gives_samples ? c->samples_given : PVR_NOWHERE));
}

static void
pvr_select_pixel(struct pvr_nir *c, const nir_def *words, unsigned rt, uint32_t at)
{
	struct pvr_storage s;
	bool last = (c->program->fragment.targets >> rt) == 1u;

	pvr_storage_target(&c->fragment->target[rt], &s);
	pvr_select_order(c, PVR_ORDER_PIXEL);
	for (unsigned i = 0; i < words->num_components; i += 2) {
		unsigned n = MIN2(words->num_components - i, 2);
		unsigned parts = s.parts != 0 ? s.parts : 2u * n;
		struct pvr_instruction in = pvr_make_pixel(s.format, parts, at + i, pvr_nir_row(c, words, i, n), n == 2);

		if (s.how == PVR_STORES_BLENDED) {
			in = pvr_make_blended(in, &s.core, pvr_ir_shared(&c->ir, PVR_SHARED_BLEND_HALVES, 0, 2));
		}
		in.field[PVR_LAST] = last && i + n == words->num_components;
		pvr_ir_put(&c->ir, in);
	}
}

static void
pvr_select_give(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	unsigned slot = nir_intrinsic_io_semantics(in).location;

	switch (slot) {
	case FRAG_RESULT_DEPTH: c->depth_given = pvr_nir_src(c, in->src[0]); break;
	case FRAG_RESULT_SAMPLE_MASK: c->samples_given = pvr_nir_src(c, in->src[0]); break;
	case PVR_STAGE_THERE: pvr_select_there(c, in); break;
	default: pvr_select_pixel(c, in->src[0].ssa, slot - FRAG_RESULT_DATA0, (uint32_t)nir_intrinsic_base(in)); break;
	}
}

static void
pvr_select_fetch(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	struct pvr_storage s;

	pvr_storage_target(&c->fragment->target[nir_intrinsic_io_semantics(in).location - FRAG_RESULT_DATA0], &s);
	pvr_select_order(c, PVR_ORDER_PIXEL);
	pvr_ir_put(&c->ir, pvr_make_pixel_load(pvr_nir_make(c, &in->def), s.format, (uint32_t)nir_intrinsic_base(in)));
}

void
pvr_select_fragment_start(struct pvr_nir *c)
{
	/* an instruction that blends has no way to a register further up */
	for (unsigned i = 0; i < PVR_TARGETS_MOST; i++) {
		struct pvr_storage s;

		if (pvr_storage_target(&c->fragment->target[i], &s) && s.how == PVR_STORES_BLENDED) {
			pvr_ir_shared(&c->ir, PVR_SHARED_BLEND_HALVES, 0, 2);
		}
	}
	/* what earlier fragments stored is there first */
	if (c->program->fragment.stores) {
		pvr_select_order(c, PVR_ORDER_RESULT);
	}
}

bool
pvr_select_fragment(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	switch (in->intrinsic) {
	case nir_intrinsic_load_barycentric_pixel:
	case nir_intrinsic_load_barycentric_sample:
	case nir_intrinsic_load_barycentric_centroid: return true;      /* the inputs say it themselves */
	case nir_intrinsic_load_interpolated_input: pvr_select_varying(c, in); return true;
	case nir_intrinsic_load_input: pvr_select_plane(c, in); return true;
	case nir_intrinsic_load_fs_input_interp_deltas: pvr_select_slopes(c, in); return true;
	case nir_intrinsic_load_frag_coord_xy: pvr_ir_put(&c->ir, pvr_make_place(pvr_nir_make(c, &in->def))); return true;
	case nir_intrinsic_load_front_face: pvr_select_is_zero(c, &in->def, PVR_SPECIAL_FRONT, true); return true;
	case nir_intrinsic_load_helper_invocation: pvr_select_is_zero(c, &in->def, PVR_SPECIAL_SAMPLES, false); return true;
	case nir_intrinsic_load_sample_mask_in: pvr_select_special(c, &in->def, PVR_SPECIAL_SAMPLES); return true;
	case nir_intrinsic_load_sample_id: pvr_select_special(c, &in->def, PVR_SPECIAL_SAMPLE); return true;
	case nir_intrinsic_load_layer_id: pvr_select_special(c, &in->def, PVR_SPECIAL_LAYER); return true;
	case nir_intrinsic_load_blend_const_color_rgba: pvr_nir_from_shared(c, &in->def, PVR_SHARED_BLEND_COLOR, 0); return true;
	case nir_intrinsic_ddx:
	case nir_intrinsic_ddx_fine:
	case nir_intrinsic_ddx_coarse: pvr_select_slope(c, in, PVR_FLOAT_DDX); return true;
	case nir_intrinsic_ddy:
	case nir_intrinsic_ddy_fine:
	case nir_intrinsic_ddy_coarse: pvr_select_slope(c, in, PVR_FLOAT_DDY); return true;
	case nir_intrinsic_load_output: pvr_select_fetch(c, in); return true;
	case nir_intrinsic_store_output: pvr_select_give(c, in); return true;
	default: return false;
	}
}
