/* SPDX-License-Identifier: MIT-0 */
/*
 * The instructions of a PowerVR 71.x core's shader processor ("USC"), as fields with names, turned into words and back.
 * What a compiler for the Pixel 10's GPU writes with, and what reads its output again. Plain C, nothing from a system.
 *
 * An instruction is one to four words; the last has its top bit set. Words at the end that would hold nothing special
 * are left out, which is why the same instruction can be four bytes or sixteen. Fourteen kinds are here. The fields'
 * bits lie scattered over the words (pvr_isa_tables.c), the same in every instruction of a kind.
 *
 * Source: measured. The vendor's compiler was given instructions with one field changed at a time and the words it made
 * were compared; none of its code, tables or shaders is here. A hundred thousand instructions with fields at random
 * came out the same. A field whose meaning is not known yet is called PVR_X and a number. The names of the MIT-licensed
 * measurements this started from (float add and multiply, loads and stores, waits) are in NOTICE.
 */
#ifndef PVR_ISA_H
#define PVR_ISA_H

#include <stdbool.h>
#include <stdint.h>

#include "pvr_isa_graphics.h"

#define PVR_ISA_WORDS   4u              /* the longest instruction */

enum pvr_kind {
	PVR_FLOAT,           /* floating point: a multiply and an add, comparisons, choices */
	PVR_INTEGER,         /* whole numbers: a multiply and an add, comparisons, choices */
	PVR_BITS,            /* logic over three words, shifts, counts */
	PVR_CONVERT,         /* one format turned into another */
	PVR_MATH,            /* reciprocals, logarithms, sines */
	PVR_MEMORY,          /* loads, stores, atomics */
	PVR_FLOW,            /* waits, branches, the end */
	PVR_MASK,            /* which instances of the task go on */
	PVR_TEXTURE,         /* an image, sampled or read: up to four numbers */
	PVR_TEXEL,           /* where in memory a texel is, for storing one */
	PVR_VARYING,         /* a fragment's: what the vertices gave, worked out for where the instance is */
	PVR_RESULT,          /* what a vertex gives, a word at a time; whether a fragment is there, and how deep */
	PVR_PIXEL,           /* a fragment's: a colour into its pixel, blended with what is there or not */
	PVR_PIXEL_LOAD,      /* ... what is in the pixel now */
	PVR_KINDS
};

/* a field; which kind has which is in the tables, and one a kind does not have must stay 0 */
enum pvr_field {
	PVR_WHEN,              /* whether it runs at all: enum pvr_when */
	PVR_ISSUE,             /* what says that it is through: enum pvr_issue */
	PVR_WAIT_FINE,         /* a bit a counter, the three PVR_ISSUE_FINE: the next instruction starts when they are through */
	PVR_WAIT_SYNC,         /* a bit a counter, the two PVR_ISSUE_SYNC: this one starts when they are through */
	PVR_DST_BANK,          /* enum pvr_bank */
	PVR_DST,
	PVR_CHAIN_BANK,        /* a float: where an operand goes as well. Whole numbers: where the upper word goes. A count: the count */
	PVR_CHAIN,             /* ... in which of its places */
	PVR_DST_FMT,
	PVR_SAT,               /* no less than 0 and no more than 1 */
	PVR_CHAIN_OP,          /* which operand, 0 to 2, as it lay in its register */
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
	PVR_S0_NEG,            /* rounded down, before that turned round, before that made positive */
	PVR_S0_FLOOR,
	PVR_S2_NEG,
	PVR_S2_FLOOR,
	PVR_OP,                /* what it does: enum pvr_float_op, pvr_integer_op, pvr_memory_op, pvr_flow_op */
	PVR_CMP,               /* enum pvr_compare for whole numbers, enum pvr_float_compare for floats */
	PVR_CMP_TO,
	PVR_S0_TYPE,
	PVR_S0_PART,
	PVR_S1_TYPE,
	PVR_S1_PART,
	PVR_S1_NEG,
	PVR_S2_TYPE,
	PVR_S2_PART,
	PVR_S3_BANK,           /* a local, a chain, or the constant 0. In logic: local 0, chain 0 or the constant 0 */
	PVR_S3,
	PVR_S3_TYPE,
	PVR_X30,
	PVR_S3_ON,             /* the comparison is with s3: of s0 when the operation is a choice, else of the sum */
	PVR_X32,
	PVR_X34,
	PVR_PRED,              /* the comparison is kept as the condition. Logic: whether nothing is left */
	PVR_IF_FALSE,          /* with PVR_CMP_ON: which operand is the result, 0 to 3 */
	PVR_IF_TRUE,
	PVR_DST_TYPE,
	PVR_WRITES,            /* 1: a result is kept */
	PVR_CMP_ON,
	PVR_MASK_WIDTH,        /* first operand of the logic: a mask so wide, PVR_BITS_... and which byte */
	PVR_MASK_PLACE,        /* ... and so far up. With PVR_NO_MASK: the operand itself */
	PVR_NO_MASK,
	PVR_LEFT_BY,           /* how far PVR_LANE1_LEFT shifts */
	PVR_LANE1,             /* second operand of the logic: enum pvr_lane1 */
	PVR_LANE1_HOW,         /* enum pvr_lane1_how */
	PVR_LANE2_S3,          /* the third is s3, not s2. The fourth is s0 */
	PVR_LUT,               /* sixteen bits: the answer for each combination, the first operand counting 1, the second 2 */
	PVR_X27,
	PVR_COUNT,             /* enum pvr_count, of s0, into the chain */
	PVR_SHIFT,             /* what the logic made, shifted right by s0: enum pvr_shift */
	PVR_X31,
	PVR_SRC_BANK,
	PVR_SRC,
	PVR_X10,
	PVR_X11,
	PVR_SRC2_BANK,
	PVR_SRC2,
	PVR_X16,
	PVR_X17,
	PVR_X22,
	PVR_FMT_BANK,
	PVR_FMT,               /* the pair of formats */
	PVR_N_BANK,
	PVR_N,
	PVR_SRC_NEG,
	PVR_SRC_ABS,
	PVR_X12,
	PVR_X13,
	PVR_FN,                /* enum pvr_math_fn */
	PVR_X7,
	PVR_ATOMIC,            /* which */
	PVR_DATA_BANK,
	PVR_DATA,
	PVR_ADDR_BANK,
	PVR_ADDR,              /* the first of the two registers with the address */
	PVR_OFF_BANK,
	PVR_OFF,               /* bytes. A branch: how many words on from its own first */
	PVR_ROWS_BANK,
	PVR_ROWS,              /* how often it is done, the registers one after the other */
	PVR_BYTES_BANK,
	PVR_BYTES,             /* of a row */
	PVR_STRIDE_BANK,
	PVR_STRIDE,            /* ... and how many bytes on each time */
	PVR_SKIP,              /* rows left out before the first: a small offset, in strides */
	PVR_X26,
	PVR_X28,
	PVR_COHERENT,          /* 1: memory that others, or the same shader in another way, look at too */
	PVR_COND,              /* when the branch is taken: enum pvr_when_branch */
	PVR_X8,
	PVR_LEVELS,            /* how far an instance's level goes up or down */
	PVR_LEVEL,             /* PVR_MASK_LEAVE: ... what it becomes */
	PVR_ASKS,              /* 1: the instance's condition has a say */
	PVR_ASKS_NOT,          /* 1: ... the other way round */
	PVR_FIRST,             /* 1: every level is 0 before */
	PVR_IMAGE_BANK,        /* the handle of an image: where its state is (state/pvr_image.h) */
	PVR_IMAGE,
	PVR_SAMPLER_BANK,      /* ... of a sampler */
	PVR_SAMPLER,
	PVR_LOD_BANK,          /* one level of detail for the whole task, or none here */
	PVR_LOD,
	PVR_LOD_HOW,           /* enum pvr_lod_how */
	PVR_LOD_EACH,          /* every instance has its own, among what is in PVR_SRC */
	PVR_PARTS,             /* how many components less one. PVR_TEXTURE_GATHER: which one */
	PVR_AS_FLOAT,          /* the result as floats; else as the texel has it */
	PVR_OFFSETS,           /* these are said to be in PVR_SRC: so many texels on */
	PVR_LAYER,             /* ... the layer of an array */
	PVR_FETCH,             /* texels are counted, not from 0 to 1, and nothing is filtered: a read */
	PVR_COMPARES,          /* ... what the texels are compared with */
	PVR_SAMPLE_NUMBER,     /* ... which of a texel's samples: of an image that has several */
	PVR_OF_FRAGMENT,       /* not understood: measured in fragment shaders, there in every one of more than one word; in no other stage */
	PVR_AXES,              /* how many coordinates less one, without the layer */
	PVR_MORE,              /* a hint: another one comes soon */
	PVR_HAS_X,             /* which coordinates of a texel are there. The third is a depth, a layer or a side */
	PVR_HAS_Y,
	PVR_HAS_Z,
	PVR_W,                 /* the coefficient with 1 / w in it */
	PVR_PERSPECTIVE,       /* enum pvr_perspective */
	PVR_HALF,              /* the result as half floats, two in a register */
	PVR_PLACE,             /* enum pvr_place */
	PVR_TO_BANK,           /* a vertex: which word of its results, a number. A fragment: the samples it has, or none here */
	PVR_TO,
	PVR_OVER,              /* 1: the colour takes the place of what is there; 0: the two are blended */
	PVR_CONST_BANK,        /* four halves for enum pvr_blend's constant, or none here */
	PVR_CONST,
	PVR_WIDE,              /* two registers are read, not one */
	PVR_LAST,              /* the last colour of this fragment */
	PVR_PIXEL_FMT,         /* enum pvr_pixel_format */
	PVR_COLOR_OP,          /* enum pvr_blend_op */
	PVR_ALPHA_OP,
	PVR_COLOR_SRC,         /* enum pvr_blend */
	PVR_COLOR_DST,
	PVR_ALPHA_SRC,         /* enum pvr_blend_alpha */
	PVR_ALPHA_DST,
	PVR_SRGB,              /* what is blended is for a texture with sRGB's curve */
	PVR_FIELDS
};

/* where an operand is */
enum pvr_bank {
	PVR_BANK_NONE = 0,
	PVR_BANK_CHAIN = 1,     /* an instance's own, a few, that the next arithmetic instruction can read without a wait */
	PVR_BANK_LOCAL = 2,     /* ... and a few there is one of for all instances of a task, not one each */
	PVR_BANK_TEMP = 4,      /* a shader instance's own registers */
	PVR_BANK_INPUT = 5,     /* ... those filled before it started */
	PVR_BANK_COEFFICIENT = 6, /* what the vertices gave for each of a fragment's inputs: enum pvr_plane */
	PVR_BANK_SHARED = 7,    /* one set for all instances of a job */
	PVR_BANK_CONSTANT = 8,  /* a table of common numbers, 0 the number 0 */
	PVR_BANK_SPECIAL = 10,  /* what the core knows of the instance */
	PVR_BANK_NUMBER = 12,   /* the field is the number itself */
	PVR_BANK_NEXT = 13,     /* PVR_CHAIN_BANK only: the register after PVR_DST */
};

enum pvr_when { PVR_ALWAYS = 1, PVR_IF_CLEAR = 2, PVR_IF_SET = 3 };     /* the condition of the last comparison kept */

enum pvr_issue { PVR_ISSUE_NONE, PVR_ISSUE_SYNC0, PVR_ISSUE_SYNC1, PVR_ISSUE_FINE0, PVR_ISSUE_FINE1, PVR_ISSUE_FINE2 };

enum pvr_float_format { PVR_FORMAT_HALF = 0, PVR_FORMAT_HIGH_HALF = 1, PVR_FORMAT_FLOAT = 2 };

/* s0 * s1 + s2, and what is left of it: the other two are the constant 0 or not looked at */
enum pvr_float_op {
	PVR_FLOAT_MAD = 0,
	PVR_FLOAT_MUL = 1,
	PVR_FLOAT_ADD = 2,      /* s0 + s2 */
	PVR_FLOAT_DDX = 3,      /* how much more s0 is one pixel to the right, and one further down: from the quad's own row or column */
	PVR_FLOAT_DDY = 4,
	PVR_FLOAT_SELECT = 7,   /* s2 or s0, after a comparison */
	PVR_FLOAT_MOVE = 8,     /* s2 */
	PVR_FLOAT_COMPARE = 9,  /* s0 with s2 */
	PVR_FLOAT_MINMAX = 10,
	PVR_FLOAT_FRACT = 11,
};

enum pvr_float_compare {
	PVR_FLOAT_NE = 0,
	PVR_FLOAT_EQ = 1,
	PVR_FLOAT_NAN = 2,
	PVR_FLOAT_INF = 3,
	PVR_FLOAT_GT = 4,
	PVR_FLOAT_GE = 5,
	PVR_FLOAT_LE = 6,
	PVR_FLOAT_LT = 7,
};

/* s0 + s1; s0 * s2; s0 * s2 + s1; s0, or one of the others after a comparison */
enum pvr_integer_op { PVR_INTEGER_ADD = 0, PVR_INTEGER_MUL = 1, PVR_INTEGER_MAD = 2, PVR_INTEGER_SELECT = 3 };

/* the upper word of a wide s0 is s2, that of a wide s1 is s3; of a narrow one PVR_S0_PART says which byte or half */
enum pvr_type {
	PVR_TYPE_U8, PVR_TYPE_S8, PVR_TYPE_U16, PVR_TYPE_S16, PVR_TYPE_U32, PVR_TYPE_S32, PVR_TYPE_U64, PVR_TYPE_S64
};

enum pvr_compare {
	PVR_COMPARE_ZERO = 0,
	PVR_COMPARE_GT_ZERO = 1,
	PVR_COMPARE_GE_ZERO = 2,
	PVR_COMPARE_EQ = 3,
	PVR_COMPARE_GT = 4,
	PVR_COMPARE_GE = 5,
	PVR_COMPARE_NE = 6,
	PVR_COMPARE_LT = 7,
	PVR_COMPARE_LE = 8,
	PVR_COMPARE_PAIR = 11,  /* none: with PVR_CMP_ON 2 of a choice, s0 is the result and s1, or 0, the register after it */
};

/* where a mask's width, its place or a distance to shift by is: one of these, and 0 to 3 for the byte (five bits of it) */
enum pvr_bits_number { PVR_BITS_S0 = 0, PVR_BITS_S1 = 4, PVR_BITS_S2 = 8, PVR_BITS_NOTHING = 12 };

enum pvr_lane1 { PVR_LANE1_S0 = 0, PVR_LANE1_S1 = 2, PVR_LANE1_S2 = 4, PVR_LANE1_S3 = 6 };

enum pvr_lane1_how { PVR_LANE1_REVERSED = 1, PVR_LANE1_LEFT = 2, PVR_LANE1_PLAIN = 3 };

enum pvr_shift {
	PVR_SHIFT_NONE = 0,
	PVR_SHIFT_RIGHT = 2,
	PVR_SHIFT_RIGHT_SIGNED = 3,
	PVR_SHIFT_RIGHT_SIGNED_HALF = 4,        /* bit 15 is the sign */
	PVR_SHIFT_RIGHT_SIGNED_FIELD = 5,       /* the top bit of the mask is; PVR_NO_MASK: bit PVR_MASK_WIDTH from s0 on */
};

/* bits that are set; the place of the first one from the top; how many are clear above it. None is set: -1 for these */
enum pvr_count { PVR_COUNT_SET = 0, PVR_COUNT_TOP = 1, PVR_COUNT_ABOVE = 3 };

/* PVR_FMT with PVR_FMT_BANK a number; PVR_N says how many registers of floats belong to it */
enum pvr_conversion {
	PVR_FLOAT_TO_S32 = 0x1e,
	PVR_FLOAT_TO_SNORM16 = 0x27,
	PVR_FLOAT_TO_U32 = 0x32,
	PVR_FLOAT_TO_UNORM16 = 0x39,
	PVR_FLOAT_TO_UNORM8 = 0x3b,
	PVR_S32_TO_FLOAT = 0x42,
	PVR_S8_TO_FLOAT = 0x46,
	PVR_U16_TO_FLOAT = 0x52,
	PVR_U32_TO_FLOAT = 0x54,
	PVR_U8_TO_FLOAT = 0x5a,
	PVR_UNORM8_TO_FLOAT = 0x5f,
};

enum pvr_math_fn {
	PVR_MATH_RCP = 0,
	PVR_MATH_RSQRT = 1,
	PVR_MATH_LOG2 = 3,
	PVR_MATH_EXP2 = 5,
	PVR_MATH_SIN = 8,
	PVR_MATH_COS = 10,
	PVR_MATH_ATAN = 12,
};

/* a fence: what others stored before they came to the group's meeting is seen by the loads behind it */
enum pvr_memory_op {
	PVR_MEMORY_FENCE = 3,
	PVR_MEMORY_STORE = 4,
	PVR_MEMORY_LOAD = 5,
	PVR_MEMORY_ATOMIC = 6,
	PVR_MEMORY_STORE_TEXEL = 10,    /* where PVR_TEXEL said, as many bytes as a texel of that image has */
};

enum pvr_atomic_op {
	PVR_ATOMIC_ADD = 0,
	PVR_ATOMIC_EXCHANGE = 2,
	PVR_ATOMIC_COMPARE = 3,         /* the new value, then the one it has to find */
	PVR_ATOMIC_UMIN = 4,
	PVR_ATOMIC_SMIN = 5,
	PVR_ATOMIC_UMAX = 6,
	PVR_ATOMIC_SMAX = 7,
	PVR_ATOMIC_AND = 8,
	PVR_ATOMIC_OR = 9,
	PVR_ATOMIC_XOR = 10,
};

enum pvr_flow_op {
	PVR_FLOW_BRANCH = 0,
	PVR_FLOW_ORDER = 7,     /* on when the fragments before in the same pixel are through with what PVR_OFF says: enum pvr_order */
	PVR_FLOW_WAIT = 10,
	PVR_FLOW_END = 12,
	PVR_FLOW_GROUP = 13,    /* on when all of the group are here */
};

/* PVR_BANK_SPECIAL */
enum pvr_special {
	/* together they say which of the groups that can run at once an instance belongs to */
	PVR_SPECIAL_CLUSTER = 9, PVR_SPECIAL_GROUP = 56,
	/* the product of the two is where a task's part of the scratch memory starts, for one instance */
	PVR_SPECIAL_SCRATCH_SLOT = 0, PVR_SPECIAL_SCRATCH_BYTES = 11,
	PVR_SPECIAL_INSTANCE = 14,      /* which of its task it is, 0 to 127 */
	/* a fragment's */
	PVR_SPECIAL_FRONT = 8,          /* not 0 on the side of the triangle the state calls the front */
	PVR_SPECIAL_SAMPLE = 16,        /* which sample, when each has an instance */
	/* the middle of its pixel, floats, counted from the picture's corner: 33 and 35 say the same from the tile's, which only
	 * shows in a picture of more than one tile. Only PVR_COMPARE_PAIR gets these */
	PVR_SPECIAL_X = 27,
	PVR_SPECIAL_Y = 29,
	PVR_SPECIAL_LAYER = 37,         /* of the targets */
	PVR_SPECIAL_SAMPLES = 49,       /* a bit for each sample it covers. 0: it is there for the derivatives of the others */
};

/* PVR_COND. The instances of a task run together, so they all go or none does; PVR_MASK is for those that differ */
enum pvr_when_branch {
	PVR_BRANCH_ALWAYS = 0,
	PVR_BRANCH_IF_NONE = 2,         /* no instance goes on here */
	PVR_BRANCH_IF_CLEAR = 5,        /* the condition, the same in all of them */
	PVR_BRANCH_IF_SET = 6,          /* ... or behind PVR_MASK_LOOP: some go round again */
};

/*
 * PVR_OP of PVR_MASK. Every instance has a level. Those at 0 go on; for the others nothing that comes has any effect,
 * whatever it is. n is PVR_LEVELS. An instance `may` when PVR_ASKS is 0 or its condition is what is asked for.
 */
enum pvr_mask_op {
	PVR_MASK_IN = 0,                /* above 0: n more. At 0, and may not: n */
	PVR_MASK_OUT = 1,               /* n less, 0 at least */
	PVR_MASK_ELSE = 2,              /* 0 becomes 1 and 1 becomes 0 */
	PVR_MASK_LOOP = 3,              /* at 0, and may not: n. If none is left at 0: n less for all, and the loop is over */
	PVR_MASK_LEAVE = 4,             /* at 0, and may: PVR_LEVEL */
};

/* PVR_OP of PVR_TEXTURE */
enum pvr_texture_op { PVR_TEXTURE_SAMPLE = 3, PVR_TEXTURE_GATHER = 4 };

/*
 * What PVR_SRC of PVR_TEXTURE starts, a register each and in this order, what is not asked for left out: the coordinates,
 * the layer, what is compared with, the level of detail (PVR_LOD_EACH), the gradients, the offsets. The gradients are x
 * by x, x by y, y by x and so on. The offsets are one register, six bits with a sign for each axis from bit 0 on. All are
 * floats but for the offsets; with PVR_FETCH coordinates, layer and level are whole numbers. The number of a sample has
 * been seen behind the two coordinates, with none of the others.
 */
enum pvr_lod_how {
	PVR_LOD_BIAS = 0,               /* a fragment's own, and what PVR_LOD_EACH says added to it */
	PVR_LOD_GIVEN = 1,
	PVR_LOD_GRADIENTS = 2,
	PVR_LOD_OWN = 3,                /* a fragment's: by how far the places its quad looks at are apart */
};

#define PVR_OFFSET_BITS         6u

/*
 * PVR_TEXEL takes whole numbers from PVR_SRC on and gives two registers for PVR_MEMORY: an address, and from bit
 * PVR_TEXEL_FORMAT on of the second eight bits of the image's format. The condition becomes set where there is no such
 * texel.
 */
#define PVR_TEXEL_FORMAT        18u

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
