/* SPDX-License-Identifier: MIT-0 */
/* Loads, stores and atomics from NIR: buffers, addresses, and a group's own memory. */
#include "pvr_nir_select.h"
#include "pvr_scratch.h"

static struct pvr_register
pvr_nir_buffer(struct pvr_nir *c, enum pvr_shared_kind kind, nir_src which)
{
	if (!nir_src_is_const(which)) {
		pvr_ir_stop(&c->ir, "a buffer that is not a constant one");
		return PVR_ZERO;
	}
	return pvr_ir_shared(&c->ir, kind, (uint32_t)nir_src_as_uint(which), 2);
}

/* an offset of 0 is none */
static struct pvr_register
pvr_nir_offset(struct pvr_nir *c, nir_src offset)
{
	return nir_src_is_const(offset) && nir_src_as_uint(offset) == 0 ? PVR_NOWHERE : pvr_nir_src(c, offset);
}

/* the group's part of the group memory. Which part: the core knows its number among all that can run at once */
static struct pvr_register
pvr_nir_group(struct pvr_nir *c)
{
	struct pvr_register number;
	struct pvr_instruction in;

	if (c->group.bank != PVR_BANK_NONE) {
		return c->group;
	}
	number = pvr_ir_value(&c->ir, 1);
	/* 128 groups a cluster at most: byte 2 of the constant 1 is 128 */
	in = pvr_make_integer(PVR_INTEGER_MAD, PVR_TYPE_U32, number, pvr_ir_number(&c->ir, 0x3f800000),
	    pvr_register(PVR_BANK_SPECIAL, PVR_SPECIAL_GROUP), pvr_register(PVR_BANK_SPECIAL, PVR_SPECIAL_CLUSTER));
	in.field[PVR_S0_TYPE] = PVR_TYPE_U8;
	in.field[PVR_S0_PART] = 2;
	/* in front of everything: it is good everywhere then */
	pvr_ir_put_at(&c->ir, 0, 0, in);
	c->group = pvr_ir_value(&c->ir, 1);
	pvr_ir_put_at(&c->ir, 0, 1, pvr_make_integer(PVR_INTEGER_MUL, PVR_TYPE_U32, c->group, number, PVR_ZERO,
	    pvr_ir_shared(&c->ir, PVR_SHARED_GROUP_BYTES, 0, 1)));
	return c->group;
}

static struct pvr_nir_place
pvr_nir_group_place(struct pvr_nir *c, struct pvr_register offset, uint32_t more)
{
	struct pvr_nir_place place = { pvr_ir_shared(&c->ir, PVR_SHARED_GROUP_MEMORY, 0, 2), pvr_ir_value(&c->ir, 1), false };
	struct pvr_register start = pvr_nir_group(c);

	if (offset.bank != PVR_BANK_NONE) {
		struct pvr_register sum = pvr_ir_value(&c->ir, 1);

		pvr_ir_put(&c->ir, pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, sum, start, offset, PVR_ZERO));
		start = sum;
	}
	pvr_ir_put(&c->ir, pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, place.offset, start, pvr_ir_number(&c->ir, more), PVR_ZERO));
	return place;
}

/* a load of whole words, or of one byte or half: what is above that is not looked at */
static bool
pvr_nir_load(struct pvr_nir *c, nir_def *def, struct pvr_nir_place from)
{
	unsigned words = pvr_nir_all_words(def);
	struct pvr_instruction in = pvr_make_load(words, pvr_nir_make(c, def), from.address, from.offset);

	if (def->bit_size < 32) {
		if (words != 1) {
			return pvr_ir_stop(&c->ir, "a load of more than one narrow number");
		}
		in.field[PVR_BYTES] = def->bit_size / 8;
	}
	pvr_ir_put(&c->ir, in);
	return true;
}

static bool
pvr_nir_store(struct pvr_nir *c, nir_intrinsic_instr *in, struct pvr_nir_place to)
{
	const nir_def *data = in->src[0].ssa;
	unsigned mask = nir_intrinsic_write_mask(in), each = pvr_nir_words(data);
	struct pvr_instruction store;

	if (data->bit_size < 32 && data->num_components != 1) {
		return pvr_ir_stop(&c->ir, "a store of more than one narrow number");
	}
	if (mask != nir_component_mask(data->num_components)) {
		return pvr_ir_stop(&c->ir, "a store with a hole in it");
	}
	store = pvr_make_store(data->num_components * each, pvr_nir_row(c, data, 0, data->num_components * each), to.address, to.offset);
	if (data->bit_size < 32) {
		store.field[PVR_BYTES] = data->bit_size / 8;
	}
	pvr_ir_put(&c->ir, store);
	return true;
}

static void
pvr_nir_atomic_put(struct pvr_nir *c, nir_def *def, enum pvr_atomic_op op, struct pvr_register from, struct pvr_nir_place at)
{
	struct pvr_register to = at.if_there ? pvr_ir_value(&c->ir, 1) : pvr_nir_make(c, def);
	struct pvr_instruction in = pvr_make_atomic(op, to, from, at.address, at.offset);

	if (at.if_there) {
		/* 0 is what a place that is not there has */
		pvr_nir_move(c, to, PVR_ZERO);
		in.field[PVR_WHEN] = PVR_IF_CLEAR;
		pvr_nir_same(c, def, &to);
	}
	pvr_ir_put(&c->ir, in);
	c->program->atomics = true;
}

bool
pvr_nir_atomic(struct pvr_nir *c, nir_intrinsic_instr *in, struct pvr_nir_place at, unsigned data, bool swap)
{
	static const struct { nir_atomic_op nir; enum pvr_atomic_op op; } list[] = {
		{ nir_atomic_op_iadd, PVR_ATOMIC_ADD }, { nir_atomic_op_umin, PVR_ATOMIC_UMIN }, { nir_atomic_op_iand, PVR_ATOMIC_AND },
		{ nir_atomic_op_umax, PVR_ATOMIC_UMAX }, { nir_atomic_op_imin, PVR_ATOMIC_SMIN }, { nir_atomic_op_imax, PVR_ATOMIC_SMAX },
		{ nir_atomic_op_ior, PVR_ATOMIC_OR }, { nir_atomic_op_ixor, PVR_ATOMIC_XOR }, { nir_atomic_op_xchg, PVR_ATOMIC_EXCHANGE },
	};
	struct pvr_register from = pvr_nir_src(c, in->src[data]);

	if (in->def.bit_size != 32) {
		return pvr_ir_stop(&c->ir, "an atomic that is not 32 bits wide");
	}
	if (swap) {
		/* the new value, then the one it has to find: NIR has them the other way round */
		struct pvr_register both = pvr_ir_value(&c->ir, 2);

		pvr_nir_move(c, both, pvr_nir_src(c, in->src[data + 1]));
		pvr_nir_move(c, pvr_ir_word(both, 1), from);
		pvr_nir_atomic_put(c, &in->def, PVR_ATOMIC_COMPARE, both, at);
		return true;
	}
	for (unsigned i = 0; i < ARRAY_SIZE(list); i++) {
		if (list[i].nir == nir_intrinsic_atomic_op(in)) {
			pvr_nir_atomic_put(c, &in->def, list[i].op, from, at);
			return true;
		}
	}
	return pvr_ir_stop(&c->ir, "an atomic operation nobody has measured");
}

static struct pvr_nir_place
pvr_nir_buffer_place(struct pvr_nir *c, enum pvr_shared_kind kind, nir_src which, nir_src offset)
{
	return (struct pvr_nir_place){ pvr_nir_buffer(c, kind, which), pvr_nir_offset(c, offset), false };
}

/* the shader's own arrays of constants */
static struct pvr_nir_place
pvr_nir_table(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	struct pvr_nir_place place = { pvr_ir_shared(&c->ir, PVR_SHARED_TABLES, 0, 2), pvr_nir_src(c, in->src[0]), false };
	struct pvr_register at = place.offset;

	if (nir_intrinsic_base(in) != 0) {
		place.offset = pvr_ir_value(&c->ir, 1);
		pvr_ir_put(&c->ir, pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, place.offset, at, pvr_ir_number(&c->ir, (uint32_t)nir_intrinsic_base(in)), PVR_ZERO));
	}
	return place;
}

static struct pvr_nir_place
pvr_nir_address(struct pvr_nir *c, nir_src address)
{
	return (struct pvr_nir_place){ pvr_nir_row(c, address.ssa, 0, 2), PVR_NOWHERE, false };
}

/* Metal's threadgroup memory, behind what the group's own program put there */
static struct pvr_nir_place
pvr_nir_own(struct pvr_nir *c, nir_intrinsic_instr *in, nir_src offset)
{
	return pvr_nir_group_place(c, pvr_nir_offset(c, offset), PVR_GROUP_OWN + (uint32_t)nir_intrinsic_base(in));
}

/* the instance's own: pvr_nir_lower_scratch() has made the offset one of the memory */
static struct pvr_nir_place
pvr_nir_scratch_place(struct pvr_nir *c, nir_src offset)
{
	struct pvr_nir_place place = { pvr_ir_shared(&c->ir, PVR_SHARED_SCRATCH, 0, 2), pvr_scratch_start(&c->ir), false };
	struct pvr_register way = pvr_nir_offset(c, offset), start = place.offset;

	if (way.bank != PVR_BANK_NONE) {
		place.offset = pvr_ir_value(&c->ir, 1);
		pvr_ir_put(&c->ir, pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, place.offset, start, way, PVR_ZERO));
	}
	return place;
}

bool
pvr_nir_memory(struct pvr_nir *c, nir_intrinsic_instr *in)
{
	switch (in->intrinsic) {
	case nir_intrinsic_load_ssbo:
		return pvr_nir_load(c, &in->def, pvr_nir_buffer_place(c, PVR_SHARED_BUFFER, in->src[0], in->src[1]));
	case nir_intrinsic_load_ubo:
		return pvr_nir_load(c, &in->def, pvr_nir_buffer_place(c, PVR_SHARED_CONSTANTS, in->src[0], in->src[1]));
	case nir_intrinsic_load_constant:
		return pvr_nir_load(c, &in->def, pvr_nir_table(c, in));
	case nir_intrinsic_load_global:
	case nir_intrinsic_load_global_constant:
		return pvr_nir_load(c, &in->def, pvr_nir_address(c, in->src[0]));
	case nir_intrinsic_load_shared:
		return pvr_nir_load(c, &in->def, pvr_nir_own(c, in, in->src[0]));
	case nir_intrinsic_load_scratch:
		return pvr_nir_load(c, &in->def, pvr_nir_scratch_place(c, in->src[0]));
	case nir_intrinsic_store_scratch:
		return pvr_nir_store(c, in, pvr_nir_scratch_place(c, in->src[1]));
	case nir_intrinsic_store_ssbo:
		return pvr_nir_store(c, in, pvr_nir_buffer_place(c, PVR_SHARED_BUFFER, in->src[1], in->src[2]));
	case nir_intrinsic_store_global:
		return pvr_nir_store(c, in, pvr_nir_address(c, in->src[1]));
	case nir_intrinsic_store_shared:
		return pvr_nir_store(c, in, pvr_nir_own(c, in, in->src[1]));
	case nir_intrinsic_ssbo_atomic:
	case nir_intrinsic_ssbo_atomic_swap:
		return pvr_nir_atomic(c, in, pvr_nir_buffer_place(c, PVR_SHARED_BUFFER, in->src[0], in->src[1]), 2,
		    in->intrinsic == nir_intrinsic_ssbo_atomic_swap);
	case nir_intrinsic_global_atomic:
	case nir_intrinsic_global_atomic_swap:
		return pvr_nir_atomic(c, in, pvr_nir_address(c, in->src[0]), 1, in->intrinsic == nir_intrinsic_global_atomic_swap);
	case nir_intrinsic_shared_atomic:
	case nir_intrinsic_shared_atomic_swap:
		return pvr_nir_atomic(c, in, pvr_nir_own(c, in, in->src[0]), 1, in->intrinsic == nir_intrinsic_shared_atomic_swap);
	case nir_intrinsic_load_workgroup_id:
		return pvr_nir_load(c, &in->def, pvr_nir_group_place(c, PVR_NOWHERE, PVR_GROUP_ID));
	default:
		return false;
	}
}
