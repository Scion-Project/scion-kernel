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
};

void
pvr_slots_begin(struct pvr_slots *slots, struct pvr_gpu *gpu)
{
	*slots = (struct pvr_slots){ .gpu = gpu };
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

static struct pvr_slot_block *
pvr_slot_block_free(struct pvr_slots *slots)
{
	for (struct pvr_slot_block *block = slots->blocks; block != NULL; block = block->next) {
		if (block->used < PVR_BLOCK_SLOTS) {
			return block;
		}
	}
	return pvr_slot_block_new(slots);
}

bool
pvr_slot_take(struct pvr_slots *slots, struct pvr_slot *slot)
{
	struct pvr_slot_block *block;
	unsigned word = 0, at;

	*slot = (struct pvr_slot){ 0 };
	pthread_mutex_lock(&slots->lock);
	if ((block = pvr_slot_block_free(slots)) != NULL) {
		while (~block->taken[word] == 0) {
			word++;
		}
		at = word * PVR_SLOT_BITS + (unsigned)__builtin_ctzll(~block->taken[word]);
		block->taken[word] |= 1ull << at % PVR_SLOT_BITS;
		block->used++;
		slots->used++;
		*slot = (struct pvr_slot){ block, (uint32_t *)((uint8_t *)block->bo.cpu + at * PVR_SLOT_BYTES), block->bo.gpu + at * PVR_SLOT_BYTES };
	}
	pthread_mutex_unlock(&slots->lock);
	return block != NULL;
}

void
pvr_slot_give(struct pvr_slots *slots, struct pvr_slot *slot)
{
	unsigned at;

	if (slot->block == NULL) {
		return;
	}
	at = (unsigned)((slot->gpu - slot->block->bo.gpu) / PVR_SLOT_BYTES);
	pthread_mutex_lock(&slots->lock);
	slot->block->taken[at / PVR_SLOT_BITS] &= ~(1ull << at % PVR_SLOT_BITS);
	slot->block->used--;
	slots->used--;
	pthread_mutex_unlock(&slots->lock);
	*slot = (struct pvr_slot){ 0 };
}
