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
	bool packs = f[PVR_FMT] == PVR_FLOAT_TO_UNORM8 || f[PVR_FMT] == PVR_FLOAT_TO_UNORM16 || f[PVR_FMT] == PVR_FLOAT_TO_SNORM16;

	return packs ? f[PVR_N] : 1u;
}

unsigned
pvr_operands(const struct pvr_instruction *in, struct pvr_operand out[PVR_OPERANDS_MOST])
{
	struct pvr_operand_list list = { in, out, 0 };
	const uint32_t *f = in->field;
	unsigned read;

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
		read = list.n;
		pvr_operand_add(&list, PVR_DST_BANK, f[PVR_FMT] == PVR_UNORM8_TO_FLOAT ? f[PVR_N] : 1, true);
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
			pvr_operand_add(&list, PVR_DATA_BANK, pvr_operand_memory_words(f), false);
		}
		read = list.n;
		if (f[PVR_OP] != PVR_MEMORY_STORE) {
			pvr_operand_add(&list, PVR_DST_BANK, f[PVR_OP] == PVR_MEMORY_ATOMIC ? 1 : pvr_operand_memory_words(f), true);
		}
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
	default: return false;
	}
}
