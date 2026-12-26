/* SPDX-License-Identifier: MIT-0 */
/*
 * How even an address is. A shader says it with every load and store, and iOS has some that promise too much: a half4 taken from
 * an array of halves, `*(device half4 *)&halves[i]`, says 8 where only 2 is sure. Apple's GPU loads it all the same. This one
 * loads words from even addresses only, so what the address is made of has the last word: halves[i] is i * 2 behind something.
 * Where the array starts is not to be seen here, and believed; so is a bare number of bytes, which may well be an even one.
 */
#include "pvr_nir_lower.h"

#include "nir_builder.h"

#define PVR_ALIGN_DEEP  16      /* further back nothing is known */
#define PVR_ALIGN_MOST  31u

static bool
pvr_nir_only_width(nir_op op)
{
	return op == nir_op_mov || op == nir_op_u2u32 || op == nir_op_i2i32 || op == nir_op_u2u64 || op == nir_op_i2i64;
}

/* how many of the lowest bits are 0 whatever happens */
static unsigned
pvr_nir_zeros(nir_scalar s, unsigned deep)
{
	s = nir_scalar_resolved(s.def, s.comp);
	if (nir_scalar_is_const(s)) {
		const uint64_t value = nir_scalar_as_uint(s);

		return value == 0 ? PVR_ALIGN_MOST : MIN2((unsigned)ffsll((long long)value) - 1u, PVR_ALIGN_MOST);
	}
	if (!nir_scalar_is_alu(s) || deep == 0) {
		return 0;
	}
	switch (nir_scalar_alu_op(s)) {
	case nir_op_iadd:
		return MIN2(pvr_nir_zeros(nir_scalar_chase_alu_src(s, 0), deep - 1), pvr_nir_zeros(nir_scalar_chase_alu_src(s, 1), deep - 1));
	case nir_op_imul:
		return MIN2(pvr_nir_zeros(nir_scalar_chase_alu_src(s, 0), deep - 1) + pvr_nir_zeros(nir_scalar_chase_alu_src(s, 1), deep - 1),
		    PVR_ALIGN_MOST);
	case nir_op_ishl: {
		const nir_scalar by = nir_scalar_chase_alu_src(s, 1);

		return MIN2(pvr_nir_zeros(nir_scalar_chase_alu_src(s, 0), deep - 1) +
		    (nir_scalar_is_const(by) ? (unsigned)nir_scalar_as_uint(by) % s.def->bit_size : 0u), PVR_ALIGN_MOST);
	}
	default:
		return pvr_nir_only_width(nir_scalar_alu_op(s)) ? pvr_nir_zeros(nir_scalar_chase_alu_src(s, 0), deep - 1) : 0;
	}
}

/* takes the address apart: `offset` gets what is constant, `mul` less if a part is a number times something */
static void
pvr_nir_even(nir_scalar s, unsigned deep, uint32_t *mul, uint32_t *offset)
{
	s = nir_scalar_resolved(s.def, s.comp);
	if (nir_scalar_is_const(s)) {
		*offset += (uint32_t)nir_scalar_as_uint(s);
	} else if (!nir_scalar_is_alu(s) || deep == 0) {
		return;
	} else if (nir_scalar_alu_op(s) == nir_op_iadd) {
		pvr_nir_even(nir_scalar_chase_alu_src(s, 0), deep - 1, mul, offset);
		pvr_nir_even(nir_scalar_chase_alu_src(s, 1), deep - 1, mul, offset);
	} else if (nir_scalar_alu_op(s) == nir_op_imul || nir_scalar_alu_op(s) == nir_op_ishl) {
		*mul = MIN2(*mul, 1u << pvr_nir_zeros(s, PVR_ALIGN_DEEP));
	} else if (pvr_nir_only_width(nir_scalar_alu_op(s))) {
		pvr_nir_even(nir_scalar_chase_alu_src(s, 0), deep - 1, mul, offset);
	}
}

static bool
pvr_nir_align_one(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	const nir_src *address = nir_get_io_offset_src(in);
	uint32_t mul, offset = 0;

	(void)b;
	(void)data;
	if (!nir_intrinsic_has_align(in) || address == NULL) {
		return false;
	}
	mul = nir_intrinsic_align_mul(in);
	pvr_nir_even(nir_get_scalar(address->ssa, 0), PVR_ALIGN_DEEP, &mul, &offset);
	if (nir_combined_align(mul, offset % mul) >= nir_combined_align(nir_intrinsic_align_mul(in), nir_intrinsic_align_offset(in))) {
		return false;
	}
	nir_intrinsic_set_align(in, mul, offset % mul);
	return true;
}

bool
pvr_nir_lower_align(nir_shader *nir)
{
	return nir_shader_intrinsics_pass(nir, pvr_nir_align_one, nir_metadata_all, NULL);
}
