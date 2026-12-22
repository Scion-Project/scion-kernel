/* SPDX-License-Identifier: MIT-0 */
#include "pvr_scratch.h"
#include "pvr_operands.h"

#include <stddef.h>

struct pvr_register
pvr_scratch_start(struct pvr_ir *ir)
{
	struct pvr_register task, all;
	struct pvr_instruction in;

	if (ir->scratch.bank != PVR_BANK_NONE) {
		return ir->scratch;
	}
	task = pvr_ir_value(ir, 1);
	all = pvr_ir_value(ir, 1);
	ir->scratch = pvr_ir_value(ir, 1);
	/* 128 * bytes * slot + stride * cluster + 4 * instance: byte 2 of the constant 1 is 128 */
	in = pvr_make_integer(PVR_INTEGER_MUL, PVR_TYPE_U32, task, pvr_ir_number(ir, 0x3f800000), PVR_ZERO,
	    pvr_register(PVR_BANK_SPECIAL, PVR_SPECIAL_SCRATCH_BYTES));
	in.field[PVR_S0_TYPE] = PVR_TYPE_U8;
	in.field[PVR_S0_PART] = 2;
	pvr_ir_put_at(ir, 0, 0, in);
	pvr_ir_put_at(ir, 0, 1, pvr_make_integer(PVR_INTEGER_MUL, PVR_TYPE_U32, all, task, PVR_ZERO,
	    pvr_register(PVR_BANK_SPECIAL, PVR_SPECIAL_SCRATCH_SLOT)));
	pvr_ir_put_at(ir, 0, 2, pvr_make_integer(PVR_INTEGER_MAD, PVR_TYPE_U32, task, pvr_ir_shared(ir, PVR_SHARED_SCRATCH_STRIDE, 0, 1), all,
	    pvr_register(PVR_BANK_SPECIAL, PVR_SPECIAL_CLUSTER)));
	pvr_ir_put_at(ir, 0, 3, pvr_make_integer(PVR_INTEGER_MAD, PVR_TYPE_U32, ir->scratch, pvr_ir_number(ir, 4), task,
	    pvr_register(PVR_BANK_SPECIAL, PVR_SPECIAL_INSTANCE)));
	return ir->scratch;
}

uint32_t
pvr_scratch_room(struct pvr_ir *ir, uint32_t words)
{
	uint32_t at = ir->scratch_bytes;

	ir->scratch_bytes += 4u * words;
	return at;
}

struct pvr_spill {
	struct pvr_ir *ir;
	uint32_t value, block, at;      /* `at`: the instruction looked at */
	uint32_t room;
};

/* in front of instruction `where`: a load or store of `words` of the value, from its word `first` on. How many instructions */
static unsigned
pvr_spill_words(struct pvr_spill *s, uint32_t where, struct pvr_register reg, uint32_t first, uint32_t words, bool store)
{
	struct pvr_register offset = pvr_scratch_start(s->ir), base = pvr_ir_shared(s->ir, PVR_SHARED_SCRATCH, 0, 2);
	uint32_t slot = s->room / 4u + first, near = slot % (PVR_SKIP_MOST + 1u);
	struct pvr_instruction in;
	unsigned n = 0;

	/* the instruction itself can leave a few out, so there is one number for several slots */
	if (slot != near) {
		struct pvr_register start = offset;

		offset = pvr_ir_value(s->ir, 1);
		pvr_ir_put_at(s->ir, s->block, where, pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, offset, start,
		    pvr_ir_number(s->ir, (slot - near) * PVR_SCRATCH_APART), PVR_ZERO));
		n++;
	}
	in = store ? pvr_make_store(words, reg, base, offset) : pvr_make_load(words, reg, base, offset);
	pvr_ir_put_at(s->ir, s->block, where + n, pvr_make_apart(in, PVR_SCRATCH_APART, near));
	return n + 1u;
}

/* one operand gets registers for as long as its instruction takes */
static void
pvr_spill_operand(struct pvr_spill *s, const struct pvr_operand *op)
{
	uint32_t *index = &s->ir->blocks[s->block].list[s->at].field[op->bank + 1u], first = pvr_ir_word_of(*index);
	struct pvr_register reg = pvr_ir_value(s->ir, op->words);

	*index = reg.index;
	if (op->written) {
		pvr_spill_words(s, s->at + 1u, reg, first, op->words, true);
	}
	if (!op->written || op->kept) {
		s->at += pvr_spill_words(s, s->at, reg, first, op->words, false);
	}
}

bool
pvr_scratch_spill(struct pvr_ir *ir, uint32_t value)
{
	struct pvr_spill s = { .ir = ir, .value = value };

	pvr_scratch_start(ir);
	s.room = pvr_scratch_room(ir, ir->words[value]);
	for (s.block = 0; s.block < ir->n_blocks; s.block++) {
		for (s.at = 0; s.at < ir->blocks[s.block].count && ir->wrong == NULL; s.at++) {
			struct pvr_operand op[PVR_OPERANDS_MOST];
			unsigned n = pvr_operands(&ir->blocks[s.block].list[s.at], op);

			for (unsigned i = 0; i < n; i++) {
				const struct pvr_instruction *in = &ir->blocks[s.block].list[s.at];

				if (in->field[op[i].bank] == PVR_BANK_VALUE && pvr_ir_value_of(in->field[op[i].bank + 1u]) == value) {
					pvr_spill_operand(&s, &op[i]);
				}
			}
		}
	}
	return ir->wrong == NULL;
}
