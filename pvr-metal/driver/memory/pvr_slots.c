/* SPDX-License-Identifier: MIT-0 */
#include "pvr_slots.h"

#include <stdlib.h>

#include "mm_log.h"

#define PVR_SLOT_BITS   64u

struct pvr_slot_block {
	struct pvr_slot_block *next;
	struct mm_bo bo;
	unsigned used;
	uint64_t taken[PVR_BLOCK_SLOTS / PVR_SLOT_BITS];
	/* given back, in an even and in an odd turn, and which that was: still taken until it is over */
	struct {
		uint64_t turn;
		unsigned n;
		uint64_t slots[PVR_BLOCK_SLOTS / PVR_SLOT_BITS];
	} back[2];
};

void
pvr_slots_begin(struct pvr_slots *slots, struct pvr_gpu *gpu, struct pvr_turns *turns)
{
	*slots = (struct pvr_slots){ .gpu = gpu, .turns = turns };
	pthread_mutex_init(&slots->lock, NULL);
}

void
pvr_slots_end(struct pvr_slots *slots)
{
	while (slots->blocks != NULL) {
		struct pvr_slot_block *block = slots->blocks;

		slots->blocks = block->next;
		slots->gpu->gpu.ops->bo_free(slots->gpu->gpu.impl, &block->bo);
		free(block);
	}
	pthread_mutex_destroy(&slots->lock);
}

static struct pvr_slot_block *
pvr_slot_block_new(struct pvr_slots *slots)
{
	struct pvr_slot_block *block = calloc(1, sizeof(*block));

	if (block == NULL || !slots->gpu->ops->heap_new(slots->gpu->gpu.impl, PVR_USER_STATES, PVR_SLOT_BLOCK, "pvr-states", &block->bo)) {
		free(block);
		mm_set_error(MM_DRIVER ": no memory for the state of a texture or a sampler");
		return NULL;
	}
	block->next = slots->blocks;
	slots->blocks = block;
	slots->n_blocks++;
	return block;
}

/* the slots of one of a block's two turns can be taken again */
static void
pvr_slot_block_sweep(struct pvr_slots *slots, struct pvr_slot_block *block, unsigned side)
{
	if (block->back[side].n == 0 || !pvr_turn_over(slots->turns, block->back[side].turn)) {
		return;
	}
	for (unsigned word = 0; word < PVR_BLOCK_SLOTS / PVR_SLOT_BITS; word++) {
		block->taken[word] &= ~block->back[side].slots[word];
		block->back[side].slots[word] = 0;
	}
	block->used -= block->back[side].n;
	slots->used -= block->back[side].n;
	block->back[side].n = 0;
}

/* the first of `count` free ones next to each other, all in one word of the map, or PVR_BLOCK_SLOTS */
static unsigned
pvr_slot_block_row(const struct pvr_slot_block *block, unsigned count)
{
	for (unsigned word = 0; block->used + count <= PVR_BLOCK_SLOTS && word < PVR_BLOCK_SLOTS / PVR_SLOT_BITS; word++) {
		uint64_t starts = ~block->taken[word];

		for (unsigned i = 1; i < count; i++) {
			starts &= starts >> 1;
		}
		if (starts != 0) {
			return word * PVR_SLOT_BITS + (unsigned)__builtin_ctzll(starts);
		}
	}
	return PVR_BLOCK_SLOTS;
}

static struct pvr_slot_block *
pvr_slot_block_free(struct pvr_slots *slots, unsigned count, unsigned *at)
{
	for (struct pvr_slot_block *block = slots->blocks; block != NULL; block = block->next) {
		if ((*at = pvr_slot_block_row(block, count)) == PVR_BLOCK_SLOTS) {
			pvr_slot_block_sweep(slots, block, 0);
			pvr_slot_block_sweep(slots, block, 1);
			*at = pvr_slot_block_row(block, count);
		}
		if (*at < PVR_BLOCK_SLOTS) {
			return block;
		}
	}
	*at = 0;
	return pvr_slot_block_new(slots);
}

/* a bit for each slot, in the word of the map they are all in */
static uint64_t
pvr_slot_bits(unsigned at, unsigned count)
{
	return ((1ull << count) - 1u) << at % PVR_SLOT_BITS;
}

bool
pvr_slot_take(struct pvr_slots *slots, unsigned count, struct pvr_slot *slot)
{
	struct pvr_slot_block *block;
	unsigned at;

	*slot = (struct pvr_slot){ 0 };
	pthread_mutex_lock(&slots->lock);
	if ((block = pvr_slot_block_free(slots, count, &at)) != NULL) {
		block->taken[at / PVR_SLOT_BITS] |= pvr_slot_bits(at, count);
		block->used += count;
		slots->used += count;
		*slot = (struct pvr_slot){ block, (uint32_t *)((uint8_t *)block->bo.cpu + at * PVR_SLOT_BYTES), block->bo.gpu + at * PVR_SLOT_BYTES,
			count };
	}
	pthread_mutex_unlock(&slots->lock);
	return block != NULL;
}

void
pvr_slot_give(struct pvr_slots *slots, struct pvr_slot *slot)
{
	struct pvr_slot_block *block = slot->block;
	uint64_t turn;
	unsigned at, side;

	if (block == NULL) {
		return;
	}
	at = (unsigned)((slot->gpu - block->bo.gpu) / PVR_SLOT_BYTES);
	pthread_mutex_lock(&slots->lock);
	turn = pvr_turn_now(slots->turns);
	side = turn % 2;
	if (block->back[side].turn != turn) {
		pvr_slot_block_sweep(slots, block, side);       /* of two turns ago or more: over */
		block->back[side].turn = turn;
	}
	block->back[side].slots[at / PVR_SLOT_BITS] |= pvr_slot_bits(at, slot->count);
	block->back[side].n += slot->count;
	pthread_mutex_unlock(&slots->lock);
	*slot = (struct pvr_slot){ 0 };
}
