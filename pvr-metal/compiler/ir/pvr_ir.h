/* SPDX-License-Identifier: MIT-0 */
/*
 * A shader while it is compiled: blocks of the core's own instructions (compiler/isa) whose operands may be values
 * that have no register yet. compiler/nir fills one, the steps of compiler/back turn it into words.
 */
#ifndef PVR_IR_H
#define PVR_IR_H

#include "pvr_make.h"

/* a bank next to those of enum pvr_bank: the register is a value's number and which of its words */
#define PVR_BANK_VALUE          64u
#define PVR_IR_WORDS_MOST       16u
#define PVR_SHAREDS_MOST        480u    /* an operand can name 512; the rest is the driver's */
#define PVR_IR_NOWHERE          UINT32_MAX
#define PVR_IR_LATER            0x20000000u     /* the first of the places that are not there yet */

struct pvr_ir_block {
	struct pvr_instruction *list;
	unsigned count, room;
	/* the blocks an instance can go on with, or PVR_IR_NOWHERE. The task itself goes on with the one behind it unless a
	 * branch says otherwise, and until there are words a branch has the number of a block for its distance */
	uint32_t next[2];
};

/* what the driver puts into the shared registers before a shader starts */
enum pvr_shared_kind {
	PVR_SHARED_NUMBER,              /* `index` itself */
	PVR_SHARED_BUFFER,              /* the address of a buffer the shader may write, two registers */
	PVR_SHARED_CONSTANTS,           /* ... of one it only reads */
	PVR_SHARED_TABLES,              /* ... of the shader's own: the program brings what is in it, two registers */
	PVR_SHARED_BUFFER_BYTES,        /* the size of a buffer */
	PVR_SHARED_GROUPS,              /* how many groups there are, three registers */
	PVR_SHARED_GROUP_SIZE,          /* how many instances a group has in each direction, three registers */
	PVR_SHARED_GROUP_MEMORY,        /* the address of the groups' own memory, two registers: PVR_GROUP_ID, PVR_GROUP_OWN */
	PVR_SHARED_GROUP_BYTES,         /* ... how much of it a group has */
	PVR_SHARED_SCRATCH,             /* the address of the instances' own memory (pvr_scratch.h), two registers */
	PVR_SHARED_SCRATCH_STRIDE,      /* ... how far one cluster's is from the next one's */
	PVR_SHARED_TEXTURE,             /* the handle of an image's state (state/pvr_image.h) */
	PVR_SHARED_TEXTURE_SIZE,        /* width, height, depth or how many layers, how many levels: four registers */
	PVR_SHARED_TEXTURE_PACK,        /* how a texel is stored: pack of state/pvr_pixel.h, then whether it is sRGB, two registers */
	PVR_SHARED_SAMPLER,             /* the handle of a sampler's state (state/pvr_sampler.h) */
	PVR_SHARED_SAMPLER_FETCH,       /* ... of pvr_sampler_fetch */
	PVR_SHARED_BLEND_COLOR,         /* the constant colour of a pipeline's blending, four registers */
	PVR_SHARED_BLEND_HALVES,        /* ... as halves, two registers */
};

struct pvr_shared {
	enum pvr_shared_kind kind;
	uint32_t index;                 /* which buffer, texture or sampler, or the number */
	uint32_t at;                    /* the first of its registers */
	uint32_t words;
};

struct pvr_ir {
	struct pvr_ir_block *blocks;
	unsigned n_blocks, blocks_room;
	uint32_t *later;                /* the block of each place pvr_ir_later() gave out */
	unsigned n_later, later_room;
	uint8_t *words;                 /* how many each value has */
	unsigned n_values, values_room;
	struct pvr_shared *shared;
	unsigned n_shared, shared_room, shared_words;
	struct pvr_register scratch;    /* pvr_scratch_start(). Bank 0: not asked for */
	unsigned scratch_bytes;         /* an instance's */
	unsigned temps;                 /* how many it needs, once the values have registers */
	unsigned at;                    /* the block instructions go to */
	const char *wrong;              /* the first thing that did not work */
};

void pvr_ir_start(struct pvr_ir *ir);
void pvr_ir_end(struct pvr_ir *ir);
/* says that the shader cannot be compiled; false */
bool pvr_ir_stop(struct pvr_ir *ir, const char *why);

uint32_t pvr_ir_block(struct pvr_ir *ir);
void pvr_ir_put(struct pvr_ir *ir, struct pvr_instruction in);
/* in front of instruction `where` of a block */
void pvr_ir_put_at(struct pvr_ir *ir, uint32_t block, unsigned where, struct pvr_instruction in);
void pvr_ir_remove(struct pvr_ir *ir, uint32_t block, unsigned where);
/* a place further on that can be gone to before it is there: next[] and branches take one for a block's number */
uint32_t pvr_ir_later(struct pvr_ir *ir);
/* ... it is a new block, the one instructions go to now */
void pvr_ir_here(struct pvr_ir *ir, uint32_t later);
/* the numbers of the blocks for all of those, once every one is there */
bool pvr_ir_settle(struct pvr_ir *ir);

/* a new value of `words` registers; its first word */
struct pvr_register pvr_ir_value(struct pvr_ir *ir, unsigned words);

static inline struct pvr_register
pvr_ir_word(struct pvr_register r, uint32_t word)
{
	return (struct pvr_register){ r.bank, r.index + word };
}

static inline uint32_t pvr_ir_value_of(uint32_t index) { return index / PVR_IR_WORDS_MOST; }
static inline uint32_t pvr_ir_word_of(uint32_t index) { return index % PVR_IR_WORDS_MOST; }

/* a number: from the core's table, or a shared register the driver fills */
struct pvr_register pvr_ir_number(struct pvr_ir *ir, uint32_t value);
struct pvr_register pvr_ir_shared(struct pvr_ir *ir, enum pvr_shared_kind kind, uint32_t index, uint32_t words);

#endif /* PVR_IR_H */
