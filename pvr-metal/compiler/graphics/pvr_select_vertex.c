/* SPDX-License-Identifier: MIT-0 */
#include "pvr_select.h"
#include "pvr_make_graphics.h"

/* the registers a vertex starts with (struct pvr_vertex_program) */
enum { PVR_VERTEX_NUMBER, PVR_VERTEX_INSTANCE, PVR_VERTEX_FIRST, PVR_VERTEX_FIRST_INSTANCE };

static struct pvr_register
pvr_select_given(struct pvr_nir *c, uint32_t which)
{
	c->program->vertex.bases |= which >= PVR_VERTEX_FIRST;
	return pvr_register(PVR_BANK_INPUT, which);
}

bool
pvr_select_vertex(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	struct pvr_register word;
	struct pvr_instruction less;

	switch (in->intrinsic) {
	case nir_intrinsic_load_vertex_id:
		word = pvr_select_given(c, PVR_VERTEX_NUMBER);
		break;
	case nir_intrinsic_load_first_vertex:
	case nir_intrinsic_load_base_vertex:
		word = pvr_select_given(c, PVR_VERTEX_FIRST);
		break;
	case nir_intrinsic_load_base_instance:
		word = pvr_select_given(c, PVR_VERTEX_FIRST_INSTANCE);
		break;
	case nir_intrinsic_load_instance_id:
		/* the core counts from the draw's first one on */
		word = pvr_nir_make(c, &in->def);
		less = pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, word, pvr_select_given(c, PVR_VERTEX_INSTANCE),
		    pvr_select_given(c, PVR_VERTEX_FIRST_INSTANCE), PVR_ZERO);
		less.field[PVR_S1_NEG] = 1;
		pvr_ir_put(&c->ir, less);
		return true;
	case nir_intrinsic_store_output:
		pvr_ir_put(&c->ir, pvr_make_word((uint32_t)nir_intrinsic_base(in), pvr_nir_src(c, in->src[0]),
		    (unsigned)nir_intrinsic_base(in) + 1u == c->program->vertex.words));
		return true;
	default:
		return false;
	}
	pvr_nir_same(c, &in->def, &word);
	return true;
}
