/* SPDX-License-Identifier: MIT-0 */
#include "pvr_ir.h"
#include "pvr_constants.h"

#include <stdlib.h>
#include <string.h>

/* room for one more; false when there is no memory, and then the shader is given up */
static bool
pvr_ir_grow(struct pvr_ir *ir, void **list, unsigned count, unsigned *room, size_t size)
{
	unsigned more = *room == 0 ? 16 : *room * 2;
	void *bigger;

	if (count < *room) {
		return true;
	}
	bigger = realloc(*list, more * size);
	if (bigger == NULL) {
		return pvr_ir_stop(ir, "no memory");
	}
	*list = bigger;
	*room = more;
	return true;
}

void
pvr_ir_start(struct pvr_ir *ir)
{
	memset(ir, 0, sizeof(*ir));
}

void
pvr_ir_end(struct pvr_ir *ir)
{
	for (unsigned i = 0; i < ir->n_blocks; i++) {
		free(ir->blocks[i].list);
	}
	free(ir->blocks);
	free(ir->later);
	free(ir->words);
	free(ir->shared);
	memset(ir, 0, sizeof(*ir));
}

bool
pvr_ir_stop(struct pvr_ir *ir, const char *why)
{
	if (ir->wrong == NULL) {
		ir->wrong = why;
	}
	return false;
}

uint32_t
pvr_ir_block(struct pvr_ir *ir)
{
	if (!pvr_ir_grow(ir, (void **)&ir->blocks, ir->n_blocks, &ir->blocks_room, sizeof(ir->blocks[0]))) {
		return 0;
	}
	ir->blocks[ir->n_blocks] = (struct pvr_ir_block){ .next = { PVR_IR_NOWHERE, PVR_IR_NOWHERE } };
	return ir->n_blocks++;
}

void
pvr_ir_put_at(struct pvr_ir *ir, uint32_t block, unsigned where, struct pvr_instruction in)
{
	struct pvr_ir_block *b = &ir->blocks[block];

	if (!pvr_ir_grow(ir, (void **)&b->list, b->count, &b->room, sizeof(b->list[0]))) {
		return;
	}
	memmove(b->list + where + 1, b->list + where, (b->count - where) * sizeof(b->list[0]));
	b->list[where] = in;
	b->count++;
}

void
pvr_ir_put(struct pvr_ir *ir, struct pvr_instruction in)
{
	pvr_ir_put_at(ir, ir->at, ir->blocks[ir->at].count, in);
}

void
pvr_ir_remove(struct pvr_ir *ir, uint32_t block, unsigned where)
{
	struct pvr_ir_block *b = &ir->blocks[block];

	b->count--;
	memmove(b->list + where, b->list + where + 1, (b->count - where) * sizeof(b->list[0]));
}

uint32_t
pvr_ir_later(struct pvr_ir *ir)
{
	if (!pvr_ir_grow(ir, (void **)&ir->later, ir->n_later, &ir->later_room, sizeof(ir->later[0]))) {
		return PVR_IR_NOWHERE;
	}
	ir->later[ir->n_later] = PVR_IR_NOWHERE;
	return PVR_IR_LATER + ir->n_later++;
}

void
pvr_ir_here(struct pvr_ir *ir, uint32_t later)
{
	ir->at = pvr_ir_block(ir);
	if (later != PVR_IR_NOWHERE) {
		ir->later[later - PVR_IR_LATER] = ir->at;
	}
}

static bool
pvr_ir_settle_one(struct pvr_ir *ir, uint32_t *block)
{
	if (*block == PVR_IR_NOWHERE || *block < PVR_IR_LATER) {
		return true;
	}
	*block = ir->later[*block - PVR_IR_LATER];
	return *block != PVR_IR_NOWHERE || pvr_ir_stop(ir, "a way to nowhere");
}

bool
pvr_ir_settle(struct pvr_ir *ir)
{
	bool good = ir->wrong == NULL;

	for (uint32_t b = 0; good && b < ir->n_blocks; b++) {
		struct pvr_ir_block *block = &ir->blocks[b];

		good = pvr_ir_settle_one(ir, &block->next[0]) && pvr_ir_settle_one(ir, &block->next[1]);
		for (unsigned i = 0; good && i < block->count; i++) {
			if (block->list[i].kind == PVR_FLOW && block->list[i].field[PVR_OP] == PVR_FLOW_BRANCH) {
				good = pvr_ir_settle_one(ir, &block->list[i].field[PVR_OFF]);
			}
		}
	}
	return good;
}

struct pvr_register
pvr_ir_value(struct pvr_ir *ir, unsigned words)
{
	if (words == 0 || words > PVR_IR_WORDS_MOST) {
		pvr_ir_stop(ir, "a value with too many words");
		words = 1;
	}
	if (!pvr_ir_grow(ir, (void **)&ir->words, ir->n_values, &ir->values_room, sizeof(ir->words[0]))) {
		return pvr_register((enum pvr_bank)PVR_BANK_VALUE, 0);
	}
	ir->words[ir->n_values] = (uint8_t)words;
	return pvr_register((enum pvr_bank)PVR_BANK_VALUE, ir->n_values++ * PVR_IR_WORDS_MOST);
}

struct pvr_register
pvr_ir_shared(struct pvr_ir *ir, enum pvr_shared_kind kind, uint32_t index, uint32_t words)
{
	for (unsigned i = 0; i < ir->n_shared; i++) {
		if (ir->shared[i].kind == kind && ir->shared[i].index == index) {
			return pvr_register(PVR_BANK_SHARED, ir->shared[i].at);
		}
	}
	if (!pvr_ir_grow(ir, (void **)&ir->shared, ir->n_shared, &ir->shared_room, sizeof(ir->shared[0]))) {
		return pvr_register(PVR_BANK_SHARED, 0);
	}
	if (ir->shared_words + words > PVR_SHAREDS_MOST) {
		pvr_ir_stop(ir, "more shared registers than there are");
		return pvr_register(PVR_BANK_SHARED, 0);
	}
	ir->shared[ir->n_shared++] = (struct pvr_shared){ kind, index, ir->shared_words, words };
	ir->shared_words += words;
	return pvr_register(PVR_BANK_SHARED, ir->shared_words - words);
}

struct pvr_register
pvr_ir_number(struct pvr_ir *ir, uint32_t value)
{
	uint32_t index;

	if (pvr_constant_find(value, &index)) {
		return pvr_register(PVR_BANK_CONSTANT, index);
	}
	return pvr_ir_shared(ir, PVR_SHARED_NUMBER, value, 1);
}
