/* SPDX-License-Identifier: MIT-0 */
/* Which registers an instruction reads and writes, and where each of them may be. */
#ifndef PVR_OPERANDS_H
#define PVR_OPERANDS_H

#include "pvr_isa.h"

#define PVR_OPERANDS_MOST       6u

struct pvr_operand {
	uint8_t bank;           /* the field with the bank; the one behind it has the register */
	uint8_t words;          /* so many registers one after the other */
	bool written;
	/* written, but something of what was there before may be left. Not said of a lower half: who puts two halves
	 * together starts with that one */
	bool kept;
};

/* the operands with a bank, those written behind those read; a number in the instruction is none. How many there are */
unsigned pvr_operands(const struct pvr_instruction *in, struct pvr_operand out[PVR_OPERANDS_MOST]);

/* a bit for each enum pvr_bank this field can name */
uint32_t pvr_operand_banks(enum pvr_kind kind, enum pvr_field field);
/* how many registers of a bank it can name */
uint32_t pvr_operand_room(enum pvr_kind kind, enum pvr_field field, enum pvr_bank bank);

/* whether it looks at the condition, and whether it makes one */
bool pvr_reads_condition(const struct pvr_instruction *in);
bool pvr_makes_condition(const struct pvr_instruction *in);

#endif /* PVR_OPERANDS_H */
