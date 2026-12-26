/* SPDX-License-Identifier: MIT-0 */
/*
 * What comes from the triangle. An input is a row of coefficients: 1 / w first if anything is over it, since only the first
 * sixteen can be that, then the smooth ones, the others, and how deep the triangle is.
 */
#include "pvr_stage.h"

#define PVR_COEFFICIENTS_MOST   128u
#define PVR_INPUT_KINDS         (PVR_INPUT_DEPTH + 1u)

struct pvr_fragment_rows {
	uint8_t parts[PVR_INPUT_KINDS][NUM_TOTAL_VARYING_SLOTS];        /* what is looked at, the first of them always */
	uint8_t at[PVR_INPUT_KINDS][NUM_TOTAL_VARYING_SLOTS];
	bool many;                      /* a pixel has several samples */
	struct pvr_fragment_program *program;
	const char **wrong;
};

/* The core's own number of the sample. What is above it the stock driver leaves out as well */
#define PVR_SAMPLE_BITS         0x1f

static enum pvr_input_kind
pvr_fragment_kind(nir_intrinsic_instr *in)
{
	nir_intrinsic_instr *where;

	if (in->intrinsic == nir_intrinsic_load_input) {
		return nir_intrinsic_io_semantics(in).location == VARYING_SLOT_PRIMITIVE_ID ? PVR_INPUT_PRIMITIVE : PVR_INPUT_FLAT;
	}
	where = nir_def_as_intrinsic(in->src[0].ssa);
	return nir_intrinsic_interp_mode(where) == INTERP_MODE_NOPERSPECTIVE ? PVR_INPUT_LINEAR : PVR_INPUT_SMOOTH;
}

/* The one sample of a pixel is in its middle, and then every place is that one, or so far from it as the shader says. Where
 * one of several is, the shader does not count out */
static bool
pvr_fragment_place(nir_intrinsic_instr *in, bool many)
{
	switch (nir_def_as_intrinsic(in->src[0].ssa)->intrinsic) {
	case nir_intrinsic_load_barycentric_pixel:
	case nir_intrinsic_load_barycentric_centroid:
	case nir_intrinsic_load_barycentric_sample:
	case nir_intrinsic_load_barycentric_at_offset:
		return true;
	case nir_intrinsic_load_barycentric_at_sample:
		return !many;
	default:
		return false;
	}
}

static unsigned
pvr_fragment_slot(nir_intrinsic_instr *in)
{
	nir_src *offset = nir_get_io_offset_src(in);
	unsigned slot = nir_intrinsic_io_semantics(in).location;

	return nir_src_is_const(*offset) ? slot + (unsigned)nir_src_as_uint(*offset) : NUM_TOTAL_VARYING_SLOTS;
}

static void
pvr_fragment_wants(struct pvr_fragment_rows *rows, enum pvr_input_kind kind, unsigned slot, unsigned parts)
{
	rows->parts[kind][slot] = MAX2(rows->parts[kind][slot], (uint8_t)parts);
}

/* the values that are not an output of the vertices, made of what the core has; then what each input needs */
static bool
pvr_fragment_known(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	struct pvr_fragment_rows *rows = data;
	nir_def *is;

	b->cursor = nir_before_instr(&in->instr);
	switch (in->intrinsic) {
	case nir_intrinsic_load_frag_coord:
		is = nir_load_frag_coord_xy(b);
		is = nir_vec4(b, nir_channel(b, is, 0), nir_channel(b, is, 1), nir_load_frag_coord_z(b), nir_load_frag_coord_w(b));
		break;
	case nir_intrinsic_load_primitive_id:
		is = nir_load_input(b, 1, 32, nir_imm_int(b, 0), .dest_type = nir_type_uint32,
		    .io_semantics = { .location = VARYING_SLOT_PRIMITIVE_ID, .num_slots = 1 });
		break;
	case nir_intrinsic_load_input:
		if (nir_intrinsic_io_semantics(in).location != VARYING_SLOT_LAYER) {
			return false;
		}
		is = nir_u2uN(b, nir_load_layer_id(b), in->def.bit_size);
		break;
	case nir_intrinsic_load_sample_id:
		rows->program->each_sample |= rows->many;
		is = rows->many ? nir_iand_imm(b, nir_load_sample_id(b), PVR_SAMPLE_BITS) : nir_imm_int(b, 0);
		break;
	case nir_intrinsic_load_barycentric_sample:
		rows->program->each_sample |= rows->many;
		return false;
	case nir_intrinsic_load_sample_pos:
	case nir_intrinsic_load_sample_pos_or_center:
		if (rows->many) {
			return pvr_stage_stop(rows->wrong, "where in its pixel a sample is");
		}
		is = nir_imm_vec2(b, 0.5f, 0.5f);
		break;
	default:
		return false;
	}
	nir_def_replace(&in->def, is);
	return true;
}

static bool
pvr_fragment_count(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	struct pvr_fragment_rows *rows = data;
	enum pvr_input_kind kind;
	unsigned slot;

	(void)b;
	switch (in->intrinsic) {
	case nir_intrinsic_load_frag_coord_z: pvr_fragment_wants(rows, PVR_INPUT_DEPTH, 0, 1); return false;
	case nir_intrinsic_load_frag_coord_w: pvr_fragment_wants(rows, PVR_INPUT_OVER_W, 0, 1); return false;
	case nir_intrinsic_load_point_coord: pvr_fragment_wants(rows, PVR_INPUT_POINT, VARYING_SLOT_PNTC, 2); return false;
	case nir_intrinsic_load_interpolated_input:
	case nir_intrinsic_load_input: break;
	default: return false;
	}
	slot = pvr_fragment_slot(in);
	if (slot >= NUM_TOTAL_VARYING_SLOTS || (in->intrinsic == nir_intrinsic_load_interpolated_input && !pvr_fragment_place(in, rows->many))) {
		return pvr_stage_stop(rows->wrong, "an input that is chosen at run time, or worked out at a place that is not known");
	}
	kind = pvr_fragment_kind(in);
	pvr_fragment_wants(rows, kind, slot, nir_intrinsic_component(in) + in->def.num_components);
	if (kind == PVR_INPUT_SMOOTH) {
		pvr_fragment_wants(rows, PVR_INPUT_OVER_W, 0, 1);
	}
	return false;
}

static bool
pvr_fragment_give(struct pvr_fragment_rows *rows, struct pvr_fragment_program *program)
{
	for (unsigned kind = 0; kind < PVR_INPUT_KINDS; kind++) {
		for (unsigned slot = 0; slot < NUM_TOTAL_VARYING_SLOTS; slot++) {
			unsigned parts = rows->parts[kind][slot];

			if (parts == 0) {
				continue;
			}
			if (program->n_inputs == PVR_LINKS_MOST || program->coefficients + parts > PVR_COEFFICIENTS_MOST) {
				return pvr_stage_stop(rows->wrong, "more inputs than there is room for");
			}
			rows->at[kind][slot] = (uint8_t)program->coefficients;
			program->input[program->n_inputs++] = (struct pvr_input){ (enum pvr_input_kind)kind, (uint8_t)slot, (uint8_t)parts,
			    (uint8_t)program->coefficients };
			program->coefficients += parts;
		}
	}
	return true;
}

/* a value where `where` says, the base being its first coefficient */
static nir_def *
pvr_fragment_varying(nir_builder *b, unsigned parts, unsigned at, bool over_w, nir_intrinsic_op where)
{
	nir_def *place = nir_load_barycentric(b, where, over_w ? INTERP_MODE_SMOOTH : INTERP_MODE_NOPERSPECTIVE);

	return nir_load_interpolated_input(b, parts, 32, place, nir_imm_int(b, 0), .base = (int)at, .dest_type = nir_type_float32,
	    .io_semantics = { .location = VARYING_SLOT_VAR0, .num_slots = 1 });
}

/* ... and as far from there as `apart` says, in pixels: the core has no instruction for it, but gives the slopes */
static nir_def *
pvr_fragment_beside(nir_builder *b, unsigned parts, unsigned at, nir_def *apart)
{
	nir_def *part[NIR_MAX_VEC_COMPONENTS];

	for (unsigned i = 0; i < parts; i++) {
		nir_def *slope = nir_load_fs_input_interp_deltas(b, 32, nir_imm_int(b, 0), .base = (int)(at + i)), *is;

		is = nir_ffma(b, nir_channel(b, apart, 0), nir_channel(b, slope, 2), pvr_fragment_varying(b, 1, at + i, false, nir_intrinsic_load_barycentric_pixel));
		part[i] = nir_ffma(b, nir_channel(b, apart, 1), nir_channel(b, slope, 1), is);
	}
	return nir_vec(b, part, parts);
}

static nir_def *
pvr_fragment_interpolated(nir_builder *b, nir_intrinsic_instr *in, unsigned at, bool over_w, const struct pvr_fragment_rows *rows)
{
	nir_intrinsic_instr *where = nir_def_as_intrinsic(in->src[0].ssa);
	nir_def *apart, *is;

	if (where->intrinsic != nir_intrinsic_load_barycentric_at_offset) {
		return pvr_fragment_varying(b, in->def.num_components, at, over_w,
		    rows->many ? where->intrinsic : nir_intrinsic_load_barycentric_pixel);
	}
	apart = nir_f2f32(b, where->src[0].ssa);
	is = pvr_fragment_beside(b, in->def.num_components, at, apart);
	return over_w ? nir_fmul(b, is, nir_frcp(b, pvr_fragment_beside(b, 1, rows->at[PVR_INPUT_OVER_W][0], apart))) : is;
}

static nir_def *
pvr_fragment_input(nir_builder *b, nir_intrinsic_instr *in, const struct pvr_fragment_rows *rows)
{
	enum pvr_input_kind kind = pvr_fragment_kind(in);
	unsigned at = rows->at[kind][pvr_fragment_slot(in)] + nir_intrinsic_component(in);
	nir_def *is;

	if (in->intrinsic == nir_intrinsic_load_interpolated_input) {
		is = pvr_fragment_interpolated(b, in, at, kind == PVR_INPUT_SMOOTH, rows);
	} else {
		is = nir_load_input(b, in->def.num_components, 32, nir_imm_int(b, 0), .base = (int)at, .dest_type = nir_type_uint32,
		    .io_semantics = { .location = kind == PVR_INPUT_PRIMITIVE ? VARYING_SLOT_PRIMITIVE_ID : VARYING_SLOT_VAR0, .num_slots = 1 });
	}
	return nir_convert_to_bit_size(b, is, nir_alu_type_get_base_type(nir_intrinsic_dest_type(in)), in->def.bit_size);
}

static bool
pvr_fragment_place_input(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	const struct pvr_fragment_rows *rows = data;
	const nir_intrinsic_op middle = nir_intrinsic_load_barycentric_pixel;
	nir_def *is;

	b->cursor = nir_before_instr(&in->instr);
	switch (in->intrinsic) {
	case nir_intrinsic_load_frag_coord_z: is = pvr_fragment_varying(b, 1, rows->at[PVR_INPUT_DEPTH][0], false, middle); break;
	case nir_intrinsic_load_frag_coord_w: is = pvr_fragment_varying(b, 1, rows->at[PVR_INPUT_OVER_W][0], false, middle); break;
	case nir_intrinsic_load_point_coord: is = pvr_fragment_varying(b, 2, rows->at[PVR_INPUT_POINT][VARYING_SLOT_PNTC], false, middle); break;
	case nir_intrinsic_load_interpolated_input:
	case nir_intrinsic_load_input: is = pvr_fragment_input(b, in, rows); break;
	default: return false;
	}
	nir_def_replace(&in->def, is);
	return true;
}

static bool
pvr_fragment_rounds(nir_op op)
{
	return op == nir_op_f2f16 || op == nir_op_f2fmp || op == nir_op_f2f16_rtne;
}

/* a value of halves as whole floats: before it was rounded, where that is at hand. A place in a texture has some 11 bits as a
 * half, its slope then 6 or so, and the soft edge that Core Animation makes of it (one over the slope) would show steps */
static nir_def *
pvr_fragment_whole(nir_builder *b, nir_def *of)
{
	nir_def *part[NIR_MAX_VEC_COMPONENTS];

	for (unsigned i = 0; i < of->num_components; i++) {
		const nir_scalar half = nir_scalar_resolved(of, i);
		const bool rounded = nir_scalar_is_alu(half) && pvr_fragment_rounds(nir_scalar_alu_op(half));
		const nir_scalar from = rounded ? nir_scalar_chase_alu_src(half, 0) : half;

		part[i] = nir_f2fN(b, nir_channel(b, from.def, from.comp), 32);
	}
	return nir_vec(b, part, of->num_components);
}

static bool
pvr_fragment_slope(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	nir_def *is, *of = in->src[0].ssa;

	(void)data;
	b->cursor = nir_before_instr(&in->instr);
	switch (in->intrinsic) {
	case nir_intrinsic_ddx:
	case nir_intrinsic_ddx_fine:
	case nir_intrinsic_ddx_coarse: break;
	case nir_intrinsic_ddy:
	case nir_intrinsic_ddy_fine:
	case nir_intrinsic_ddy_coarse: break;
	default: return false;
	}
	if (of->bit_size == 32) {
		return false;
	}
	of = pvr_fragment_whole(b, of);
	is = in->intrinsic == nir_intrinsic_ddx || in->intrinsic == nir_intrinsic_ddx_fine || in->intrinsic == nir_intrinsic_ddx_coarse ?
	    nir_ddx(b, of) : nir_ddy(b, of);
	nir_def_replace(&in->def, nir_f2fN(b, is, in->def.bit_size));
	return true;
}

bool
pvr_fragment_inputs(nir_shader *nir, const struct pvr_fragment_state *state, struct pvr_fragment_program *program, const char **wrong)
{
	struct pvr_fragment_rows rows = { .many = state->samples_log2 != 0, .program = program, .wrong = wrong };

	NIR_PASS(_, nir, nir_shader_intrinsics_pass, pvr_fragment_known, nir_metadata_control_flow, &rows);
	NIR_PASS(_, nir, nir_opt_dce);
	nir_shader_intrinsics_pass(nir, pvr_fragment_count, nir_metadata_all, &rows);
	if (*wrong != NULL || !pvr_fragment_give(&rows, program)) {
		return false;
	}
	NIR_PASS(_, nir, nir_shader_intrinsics_pass, pvr_fragment_place_input, nir_metadata_control_flow, &rows);
	NIR_PASS(_, nir, nir_shader_intrinsics_pass, pvr_fragment_slope, nir_metadata_control_flow, NULL);
	return true;
}
