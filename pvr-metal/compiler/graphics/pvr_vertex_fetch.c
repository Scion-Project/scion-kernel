/* SPDX-License-Identifier: MIT-0 */
/* A vertex's attributes: the shader loads them out of the buffers itself, and makes floats or numbers of them. */
#include "pvr_vertex_fetch.h"

#include "nir_format_convert.h"
#include "util/format/u_format.h"

static nir_def *
pvr_vertex_index(nir_builder *b, const struct pvr_attribute *a)
{
	nir_def *instance;

	switch (a->step) {
	case PVR_STEP_VERTEX:
		return nir_load_vertex_id(b);
	case PVR_STEP_INSTANCE:
		if (a->rate <= 1) {
			return nir_iadd(b, nir_load_instance_id(b), nir_load_base_instance(b));
		}
		/* the draw's first instance is not divided */
		instance = nir_udiv_imm(b, nir_load_instance_id(b), a->rate);
		return nir_iadd(b, instance, nir_load_base_instance(b));
	default:
		return nir_imm_int(b, 0);
	}
}

/* its bytes in whole words. Never more is read than there is: the next one may be on a page nobody has */
static nir_def *
pvr_vertex_words(nir_builder *b, const struct pvr_attribute *a, unsigned bytes)
{
	uint32_t apart = a->stride | a->offset | 4u, align = apart & (0u - apart), unit = MIN2(bytes % 4u != 0 ? bytes & (0u - bytes) : 4u, 4u);
	nir_def *at = nir_iadd_imm(b, nir_imul_imm(b, pvr_vertex_index(b, a), a->stride), a->offset), *all;

	all = nir_load_ubo(b, bytes / unit, unit * 8u, nir_imm_int(b, (int)a->buffer), at, .align_mul = align, .align_offset = 0, .range_base = 0, .range = ~0);
	if (unit == 4) {
		return all;
	}
	all = nir_pad_vector_imm_int(b, all, 0, DIV_ROUND_UP(bytes, 4) * 4u / unit);
	return nir_extract_bits(b, &all, 1, 0, DIV_ROUND_UP(bytes, 4), 32);
}

nir_def *
pvr_vertex_fetch(nir_builder *b, const struct pvr_attribute *a)
{
	return nir_format_unpack_rgba(b, pvr_vertex_words(b, a, util_format_get_blocksize(a->format)), a->format);
}
