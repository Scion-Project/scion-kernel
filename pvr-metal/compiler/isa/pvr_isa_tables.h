/* SPDX-License-Identifier: MIT-0 */
/* What pvr_isa.c needs of pvr_isa_tables.c. Not for others. */
#ifndef PVR_ISA_TABLES_H
#define PVR_ISA_TABLES_H

#include "pvr_isa.h"

/* a field that is a number: where each of its bits is, a word times 32 and the bit in it */
struct pvr_isa_number {
	uint8_t field, width;
	uint8_t bit[32];
};

#define PVR_NO_INDEX    255u

/*
 * One value of a field that is one of a list: the bits it turns over. Where it is a bank, the field behind it is the
 * register in that bank, and `room` how many bits of that there are: 8 for the temps, 4 for the locals. A bank with less
 * room has the rest of the register's bits for its own.
 */
struct pvr_isa_value {
	uint8_t field, value, room;
	uint32_t flip[PVR_ISA_WORDS];
};

struct pvr_isa_kind {
	uint8_t words;                          /* the longest */
	uint32_t fixed[PVR_ISA_WORDS];          /* the words with every number 0 and no value's bits turned over */
	uint32_t left_out[PVR_ISA_WORDS];       /* what a word that is not there holds */
	const struct pvr_isa_number *numbers;
	const struct pvr_isa_value *values;     /* a field's all together */
	uint8_t n_numbers, n_values;
};

extern const struct pvr_isa_kind pvr_isa_kinds[PVR_KINDS];

#endif /* PVR_ISA_TABLES_H */
