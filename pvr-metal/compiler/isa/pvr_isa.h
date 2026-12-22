/* SPDX-License-Identifier: MIT-0 */
/*
 * The instructions of a PowerVR 71.x core's shader processor ("USC"), as fields with names, turned into words and back.
 * What a compiler for the Pixel 10's GPU writes with, and what reads its output again. Plain C, nothing from a system.
 *
 * An instruction is one to four words; the last has its top bit set. Words at the end that would hold nothing special
 * are left out, which is why the same instruction can be four bytes or sixteen. Seven kinds are here. The fields'
 * bits lie scattered over the words (pvr_isa_tables.c), the same in every instruction of a kind.
 *
 * Source: measured. The vendor's compiler was given instructions with one field changed at a time and the words it made
 * were compared; none of its code, tables or shaders is here. Eighty-nine thousand instructions with fields at random
 * came out the same. A field whose meaning is not known yet is called PVR_X and a number. The names of the MIT-licensed
 * measurements this started from (float add and multiply, loads and stores, waits) are in NOTICE.
 */
#ifndef PVR_ISA_H
#define PVR_ISA_H

#include <stdbool.h>
#include <stdint.h>

#define PVR_ISA_WORDS   4u              /* the longest instruction */

enum pvr_kind {
	PVR_FLOAT,           /* floating point: a multiply and an add, comparisons, choices */
	PVR_INTEGER,         /* whole numbers: a multiply and an add, comparisons, choices */
	PVR_BITS,            /* logic over three words, shifts, counts */
	PVR_CONVERT,         /* one format turned into another */
	PVR_MATH,            /* reciprocals, logarithms, sines */
	PVR_MEMORY,          /* loads, stores, atomics */
	PVR_FLOW,            /* waits, branches, the end */
	PVR_KINDS
};

/* a field; which kind has which is in the tables, and one a kind does not have must stay 0 */
enum pvr_field {
	PVR_RPT,               /* how often it runs, 1 and up */
	PVR_ISSUE,             /* what says that it is through: enum pvr_issue */
	PVR_WAIT_FINE,         /* a bit a counter that has to be through before it starts: the three PVR_ISSUE_FINE */
	PVR_WAIT_SYNC,         /* ... and the two PVR_ISSUE_SYNC */
	PVR_DST_BANK,          /* enum pvr_bank */
	PVR_DST,
	PVR_CHAIN_BANK,        /* the result goes to the chain or a local as well: enum pvr_bank */
	PVR_CHAIN,             /* ... in which of its places */
	PVR_DST_FMT,
	PVR_SAT,
	PVR_CHAIN_OP,
	PVR_S0_BANK,
	PVR_S0,
	PVR_S0_FMT,
	PVR_S0_ABS,
	PVR_S1_BANK,
	PVR_S1,
	PVR_S1_FMT,
	PVR_S1_ABS,
	PVR_S2_BANK,
	PVR_S2,
	PVR_S2_FMT,
	PVR_S2_ABS,
	PVR_S0_NEG,            /* the operand turned round, before that made positive, before that rounded down */
	PVR_S0_FLOOR,
	PVR_S2_NEG,
	PVR_S2_FLOOR,
	PVR_OP,                /* what it does: enum pvr_float_op, pvr_integer_op, pvr_memory_op, pvr_flow_op */
	PVR_CMP,               /* enum pvr_compare for whole numbers; for floats measured only */
	PVR_CMP_TO,
	PVR_S0_TYPE,
	PVR_S0_PART,
	PVR_S1_TYPE,
	PVR_S1_PART,
	PVR_S1_NEG,
	PVR_S2_TYPE,
	PVR_S2_PART,
	PVR_S3_BANK,
	PVR_S3,
	PVR_S3_TYPE,
	PVR_X30,
	PVR_S3_ON,
	PVR_X32,
	PVR_X34,
	PVR_PRED,
	PVR_IF_FALSE,
	PVR_IF_TRUE,
	PVR_DST_TYPE,
	PVR_X39,
	PVR_CMP_ON,
	PVR_X18,
	PVR_X19,
	PVR_X20,
	PVR_X21,
	PVR_X22,
	PVR_X23,
	PVR_X24,
	PVR_LUT,               /* sixteen bits: the answer for each combination */
	PVR_X27,
	PVR_COUNT,
	PVR_SHIFT,
	PVR_X31,
	PVR_SRC_BANK,
	PVR_SRC,
	PVR_X10,
	PVR_X11,
	PVR_SRC2_BANK,
	PVR_SRC2,
	PVR_X16,
	PVR_X17,
	PVR_FMT_BANK,
	PVR_FMT,               /* the pair of formats */
	PVR_N_BANK,
	PVR_N,
	PVR_SRC_NEG,
	PVR_SRC_ABS,
	PVR_X13,
	PVR_FN,                /* enum pvr_math_fn */
	PVR_X7,
	PVR_ATOMIC,            /* which */
	PVR_DATA_BANK,
	PVR_DATA,
	PVR_ADDR_BANK,
	PVR_ADDR,              /* the first of the two registers with the address */
	PVR_OFF_BANK,
	PVR_OFF,               /* a branch: how many words on */
	PVR_COUNT_X_BANK,
	PVR_COUNT_X,           /* how many rows */
	PVR_BYTES_BANK,
	PVR_BYTES,             /* ... of a store or a load */
	PVR_COUNT_Y_BANK,
	PVR_COUNT_Y,
	PVR_X25,
	PVR_X26,
	PVR_X28,
	PVR_X29,
	PVR_COND,              /* when the branch is taken */
	PVR_X8,
	PVR_FIELDS
};

/* where an operand is */
enum pvr_bank {
	PVR_BANK_NONE = 0,
	PVR_BANK_CHAIN = 1,     /* what the instruction before put into its chain */
	PVR_BANK_LOCAL = 2,     /* a few registers that do not outlive a wait */
	PVR_BANK_TEMP = 4,      /* a shader instance's own registers */
	PVR_BANK_INPUT = 5,     /* ... those filled before it started */
	PVR_BANK_SHARED = 7,    /* one set for all instances of a job */
	PVR_BANK_CONSTANT = 8,  /* a table of common numbers, 0 the number 0 */
	PVR_BANK_NUMBER = 12,   /* the field is the number itself */
};

enum pvr_issue { PVR_ISSUE_NONE, PVR_ISSUE_SYNC0, PVR_ISSUE_SYNC1, PVR_ISSUE_FINE0, PVR_ISSUE_FINE1, PVR_ISSUE_FINE2 };

/* s0 * s1 + s2, and what is left of it: the other two are the constant 0 or not looked at */
enum pvr_float_op {
	PVR_FLOAT_MAD = 0,
	PVR_FLOAT_MUL = 1,
	PVR_FLOAT_ADD = 2,      /* s0 + s2 */
	PVR_FLOAT_SELECT = 7,   /* s2 or s0, after a comparison */
	PVR_FLOAT_MOVE = 8,     /* s2 */
	PVR_FLOAT_COMPARE = 9,  /* s0 with s2 */
	PVR_FLOAT_MINMAX = 10,
	PVR_FLOAT_FRACT = 11,
};

enum pvr_integer_op { PVR_INTEGER_ADD = 0, PVR_INTEGER_MUL = 1, PVR_INTEGER_MAD = 2, PVR_INTEGER_SELECT = 3 };

enum pvr_math_fn {
	PVR_MATH_RCP = 0,
	PVR_MATH_RSQRT = 1,
	PVR_MATH_LOG2 = 3,
	PVR_MATH_EXP2 = 5,
	PVR_MATH_SIN = 8,
	PVR_MATH_COS = 10,
};

enum pvr_memory_op { PVR_MEMORY_STORE = 4, PVR_MEMORY_LOAD = 5 };

enum pvr_flow_op { PVR_FLOW_BRANCH = 0, PVR_FLOW_WAIT = 10, PVR_FLOW_END = 12 };

struct pvr_instruction {
	enum pvr_kind kind;
	uint32_t field[PVR_FIELDS];
};

/* how many words it became; 0 with nothing written: a kind, a field or a value there is no way to say */
unsigned pvr_isa_encode(const struct pvr_instruction *in, uint32_t words[PVR_ISA_WORDS]);

/* the instruction at `words`, of which `n` may be read. How many words it is; 0: none known, `out` not written. What it
 * takes for an instruction comes out of pvr_isa_encode() the same again */
unsigned pvr_isa_decode(const uint32_t *words, unsigned n, struct pvr_instruction *out);

bool pvr_isa_has(enum pvr_kind kind, enum pvr_field field);

#endif /* PVR_ISA_H */
