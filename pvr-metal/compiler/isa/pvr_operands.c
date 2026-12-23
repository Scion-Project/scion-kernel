/* SPDX-License-Identifier: MIT-0 */
#include "pvr_operands.h"
#include "pvr_isa_tables.h"

struct pvr_operand_list {
	const struct pvr_instruction *in;
	struct pvr_operand *out;
	unsigned n;
};

static void
pvr_operand_add(struct pvr_operand_list *list, enum pvr_field bank, uint32_t words, bool written)
{
	uint32_t where = list->in->field[bank];

	if (where != PVR_BANK_NONE && where != PVR_BANK_NUMBER && where != PVR_BANK_NEXT && words != 0) {
		list->out[list->n++] = (struct pvr_operand){ (uint8_t)bank, (uint8_t)words, written, false };
	}
}

static uint32_t
pvr_operand_memory_words(const uint32_t *f)
{
	return f[PVR_ROWS] * ((f[PVR_BYTES] + 3u) / 4u);
}

/* the registers a conversion reads: packing takes a register for each number */
static uint32_t
pvr_operand_packed(const uint32_t *f)
{
	bool packs = f[PVR_FMT_BANK] != PVR_BANK_NUMBER || f[PVR_FMT] == PVR_FLOAT_TO_UNORM8 || f[PVR_FMT] == PVR_FLOAT_TO_UNORM16 || f[PVR_FMT] == PVR_FLOAT_TO_SNORM16;

	return packs ? f[PVR_N] : 1u;
}

/* what is in the row of registers a texture instruction reads (pvr_make_texture) */
static uint32_t
pvr_operand_source(const uint32_t *f)
{
	uint32_t axes = f[PVR_AXES] + 1u;

	return axes + f[PVR_SAMPLE_NUMBER] + f[PVR_LAYER] + f[PVR_COMPARES] + f[PVR_LOD_EACH] +
	    (f[PVR_LOD_HOW] == PVR_LOD_GRADIENTS ? 2u * axes : 0) + f[PVR_OFFSETS];
}

static void
pvr_operands_texture(struct pvr_operand_list *list, unsigned *read)
{
	const uint32_t *f = list->in->field;

	pvr_operand_add(list, PVR_IMAGE_BANK, 1, false);
	if (list->in->kind == PVR_TEXEL) {
		pvr_operand_add(list, PVR_SRC_BANK, f[PVR_HAS_X] + f[PVR_HAS_Y] + f[PVR_HAS_Z], false);
	} else {
		pvr_operand_add(list, PVR_SAMPLER_BANK, 1, false);
		pvr_operand_add(list, PVR_LOD_BANK, 1, false);
		pvr_operand_add(list, PVR_SRC_BANK, pvr_operand_source(f), false);
	}
	*read = list->n;
	pvr_operand_add(list, PVR_DST_BANK, list->in->kind == PVR_TEXEL ? 2 : f[PVR_OP] == PVR_TEXTURE_GATHER ? 4 : f[PVR_PARTS] + 1u, true);
}

/* the number of registers a conversion makes: which format a register asks for is not known here */
static uint32_t
pvr_operand_converted(const uint32_t *f)
{
	return f[PVR_FMT_BANK] != PVR_BANK_NUMBER ? 4 : f[PVR_FMT] == PVR_UNORM8_TO_FLOAT ? f[PVR_N] : 1;
}

/* what only vertices and fragments have (pvr_make_graphics.h) */
static void
pvr_operands_graphics(struct pvr_operand_list *list, unsigned *read)
{
	const uint32_t *f = list->in->field;

	switch (list->in->kind) {
	case PVR_RESULT:
		pvr_operand_add(list, PVR_SRC_BANK, 1, false);
		pvr_operand_add(list, PVR_TO_BANK, 1, false);
		*read = list->n;
		break;
	case PVR_PIXEL:
		pvr_operand_add(list, PVR_SRC_BANK, f[PVR_WIDE] + 1u, false);
		pvr_operand_add(list, PVR_CONST_BANK, 2, false);
		*read = list->n;
		break;
	case PVR_PIXEL_LOAD:
		pvr_operand_add(list, PVR_DST_BANK, 2, true);
		break;
	default:
		pvr_operand_add(list, PVR_DST_BANK, f[PVR_HALF] != 0 ? (f[PVR_ROWS] + 1u) / 2u : f[PVR_ROWS], true);
		break;
	}
}

unsigned
pvr_operands(const struct pvr_instruction *in, struct pvr_operand out[PVR_OPERANDS_MOST])
{
	struct pvr_operand_list list = { in, out, 0 };
	const uint32_t *f = in->field;
	unsigned read = 0;

	switch (in->kind) {
	case PVR_FLOAT:
	case PVR_INTEGER:
	case PVR_BITS:
		pvr_operand_add(&list, PVR_S0_BANK, 1, false);
		pvr_operand_add(&list, PVR_S1_BANK, 1, false);
		pvr_operand_add(&list, PVR_S2_BANK, 1, false);
		if (in->kind != PVR_FLOAT) {
			pvr_operand_add(&list, PVR_S3_BANK, 1, false);
		}
		read = list.n;
		pvr_operand_add(&list, PVR_DST_BANK, f[PVR_CHAIN_BANK] == PVR_BANK_NEXT ? 2 : 1, true);
		pvr_operand_add(&list, PVR_CHAIN_BANK, 1, true);
		break;
	case PVR_CONVERT:
		pvr_operand_add(&list, PVR_SRC_BANK, pvr_operand_packed(f), false);
		pvr_operand_add(&list, PVR_FMT_BANK, 1, false);
		read = list.n;
		pvr_operand_add(&list, PVR_DST_BANK, pvr_operand_converted(f), true);
		break;
	case PVR_MATH:
		pvr_operand_add(&list, PVR_SRC_BANK, 1, false);
		read = list.n;
		pvr_operand_add(&list, PVR_DST_BANK, 1, true);
		break;
	case PVR_MEMORY:
		pvr_operand_add(&list, PVR_ADDR_BANK, 2, false);
		pvr_operand_add(&list, PVR_OFF_BANK, 1, false);
		if (f[PVR_OP] != PVR_MEMORY_LOAD) {
			pvr_operand_add(&list, PVR_DATA_BANK, f[PVR_OP] == PVR_MEMORY_STORE_TEXEL ? 4 : pvr_operand_memory_words(f), false);
		}
		read = list.n;
		if (f[PVR_OP] != PVR_MEMORY_STORE && f[PVR_OP] != PVR_MEMORY_STORE_TEXEL) {
			pvr_operand_add(&list, PVR_DST_BANK, f[PVR_OP] == PVR_MEMORY_ATOMIC ? 1 : pvr_operand_memory_words(f), true);
		}
		break;
	case PVR_TEXTURE:
	case PVR_TEXEL:
		pvr_operands_texture(&list, &read);
		break;
	case PVR_VARYING:
	case PVR_RESULT:
	case PVR_PIXEL:
	case PVR_PIXEL_LOAD:
		pvr_operands_graphics(&list, &read);
		break;
	default:
		return 0;
	}
	for (unsigned i = read; i < list.n; i++) {
		out[i].kept = f[PVR_WHEN] != PVR_ALWAYS || (in->kind == PVR_FLOAT && out[i].bank == PVR_DST_BANK && f[PVR_DST_FMT] == PVR_FORMAT_HIGH_HALF);
	}
	return list.n;
}

uint32_t
pvr_operand_banks(enum pvr_kind kind, enum pvr_field field)
{
	const struct pvr_isa_kind *k = &pvr_isa_kinds[kind];
	uint32_t banks = 0;

	for (unsigned i = 0; i < k->n_values; i++) {
		if (k->values[i].field == field) {
			banks |= 1u << k->values[i].value;
		}
	}
	return banks;
}

uint32_t
pvr_operand_room(enum pvr_kind kind, enum pvr_field field, enum pvr_bank bank)
{
	const struct pvr_isa_kind *k = &pvr_isa_kinds[kind];

	for (unsigned i = 0; i < k->n_values; i++) {
		if (k->values[i].field == field && k->values[i].value == bank) {
			return 1u << k->values[i].room;
		}
	}
	return 0;
}

bool
pvr_reads_condition(const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;

	if (in->kind == PVR_FLOW) {
		return f[PVR_OP] == PVR_FLOW_BRANCH && (f[PVR_COND] == PVR_BRANCH_IF_CLEAR || f[PVR_COND] == PVR_BRANCH_IF_SET);
	}
	if (in->kind == PVR_MASK) {
		return f[PVR_ASKS] != 0;
	}
	if (in->kind == PVR_RESULT) {
		return (f[PVR_OP] & PVR_RESULT_FRAGMENT) != 0 && f[PVR_TO_BANK] != PVR_BANK_NUMBER;
	}
	if (in->kind == PVR_PIXEL) {
		return false;
	}
	return f[PVR_WHEN] != PVR_ALWAYS || (in->kind == PVR_FLOAT && f[PVR_OP] == PVR_FLOAT_SELECT);
}

bool
pvr_makes_condition(const struct pvr_instruction *in)
{
	const uint32_t *f = in->field;

	switch (in->kind) {
	case PVR_FLOAT: return f[PVR_OP] != PVR_FLOAT_MINMAX && (f[PVR_OP] == PVR_FLOAT_COMPARE || f[PVR_CMP] != 0);
	case PVR_INTEGER:
	case PVR_BITS: return f[PVR_PRED] != 0;
	case PVR_MASK: return f[PVR_OP] == PVR_MASK_LOOP;
	case PVR_TEXEL: return true;
	default: return false;
	}
}
