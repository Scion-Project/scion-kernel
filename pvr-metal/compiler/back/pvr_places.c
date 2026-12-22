/* SPDX-License-Identifier: MIT-0 */
/*
 * Not every operand can be in every bank (pvr_operand_banks). One that is where its instruction cannot have it gets a
 * move in front, or behind if it is written.
 */
#include "pvr_back.h"
#include "pvr_operands.h"

#include <stddef.h>

static bool
pvr_places_fits(const struct pvr_instruction *in, const struct pvr_operand *op)
{
	uint32_t bank = in->field[op->bank], index = in->field[op->bank + 1u], can = pvr_operand_banks(in->kind, (enum pvr_field)op->bank);

	if (bank == PVR_BANK_VALUE) {
		/* where only a local will do there is always a new value: there are few, so none is held for long */
		return (can >> PVR_BANK_TEMP & 1u) != 0;
	}
	/* the fourth operand of a whole-number instruction knows one constant, 0 */
	return (can >> bank & 1u) != 0 && !(op->bank == PVR_S3_BANK && bank == PVR_BANK_CONSTANT && index != 0);
}

/* the operand by way of a value of its own */
static bool
pvr_places_move(struct pvr_ir *ir, uint32_t block, unsigned *at, const struct pvr_operand *op)
{
	struct pvr_instruction *in = &ir->blocks[block].list[*at];
	struct pvr_register was = pvr_register((enum pvr_bank)in->field[op->bank], in->field[op->bank + 1u]);
	struct pvr_register new = pvr_ir_value(ir, op->words);

	if (op->written && op->kept) {
		return pvr_ir_stop(ir, "part of a register is written where it cannot be");
	}
	in->field[op->bank] = new.bank;
	in->field[op->bank + 1u] = new.index;
	for (unsigned w = 0; w < op->words && ir->wrong == NULL; w++) {
		if (op->written) {
			pvr_ir_put_at(ir, block, *at + 1u + w, pvr_make_move(pvr_ir_word(was, w), pvr_ir_word(new, w)));
		} else {
			pvr_ir_put_at(ir, block, *at, pvr_make_move(pvr_ir_word(new, w), pvr_ir_word(was, w)));
			*at += 1;
		}
	}
	return ir->wrong == NULL;
}

bool
pvr_back_places(struct pvr_ir *ir)
{
	unsigned known = ir->n_values;

	for (uint32_t b = 0; b < ir->n_blocks; b++) {
		for (unsigned i = 0; i < ir->blocks[b].count; i++) {
			struct pvr_operand op[PVR_OPERANDS_MOST];
			unsigned n = pvr_operands(&ir->blocks[b].list[i], op);

			for (unsigned k = 0; k < n; k++) {
				struct pvr_instruction *in = &ir->blocks[b].list[i];

				/* what this made is right as it is */
				if (in->field[op[k].bank] == PVR_BANK_VALUE && pvr_ir_value_of(in->field[op[k].bank + 1u]) >= known) {
					continue;
				}
				if (!pvr_places_fits(in, &op[k]) && !pvr_places_move(ir, b, &i, &op[k])) {
					return false;
				}
			}
		}
	}
	return ir->wrong == NULL;
}
