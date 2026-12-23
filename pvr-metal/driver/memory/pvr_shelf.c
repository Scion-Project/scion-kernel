/* SPDX-License-Identifier: MIT-0 */
#include "pvr_shelf.h"

#include <stdlib.h>

/* what a room keeps free behind a shader, and what an alignment can cost */
#define PVR_SHELF_MARGIN        0x1000u

struct pvr_shelf_block {
	struct pvr_shelf_block *next;
	struct mm_bo bo;
	unsigned users;                 /* pipelines, and one more while it is the one that is filled */
	uint64_t turn;                  /* when it was dropped */
};

void
pvr_shelf_begin(struct pvr_shelf *shelf, struct pvr_gpu *gpu, struct pvr_turns *turns)
{
	*shelf = (struct pvr_shelf){ .gpu = gpu, .turns = turns };
	pthread_mutex_init(&shelf->lock, NULL);
}

static void
pvr_shelf_free(struct pvr_shelf *shelf, struct pvr_shelf_block *block)
{
	shelf->blocks--;
	shelf->bytes -= block->bo.size;
	shelf->gpu->gpu.ops->bo_free(shelf->gpu->gpu.impl, &block->bo);
	free(block);
}

/* all: the device goes, and no pass is left */
static void
pvr_shelf_sweep(struct pvr_shelf *shelf, bool all)
{
	struct pvr_shelf_block **link = &shelf->dropped;

	while (*link != NULL) {
		struct pvr_shelf_block *block = *link;

		if (all || pvr_turn_over(shelf->turns, block->turn)) {
			*link = block->next;
			pvr_shelf_free(shelf, block);
		} else {
			link = &block->next;
		}
	}
}

static void
pvr_shelf_leave(struct pvr_shelf *shelf, struct pvr_shelf_block *block)
{
	if (block != NULL && --block->users == 0) {
		block->turn = pvr_turn_now(shelf->turns);
		block->next = shelf->dropped;
		shelf->dropped = block;
	}
}

void
pvr_shelf_end(struct pvr_shelf *shelf)
{
	for (unsigned kind = 0; kind < PVR_ROOMS; kind++) {
		pvr_shelf_leave(shelf, shelf->now[kind]);
	}
	pvr_shelf_sweep(shelf, true);
	pthread_mutex_destroy(&shelf->lock);
}

void
pvr_shelf_open(struct pvr_shelf *shelf)
{
	pthread_mutex_lock(&shelf->lock);
	pvr_shelf_sweep(shelf, false);
}

void
pvr_shelf_close(struct pvr_shelf *shelf)
{
	pthread_mutex_unlock(&shelf->lock);
}

/* another block for a room that is full */
static bool
pvr_shelf_change(struct pvr_shelf *shelf, enum pvr_room_kind kind, uint32_t least)
{
	const uint64_t size = least + PVR_SHELF_MARGIN > PVR_SHELF_BLOCK ? (least + PVR_SHELF_MARGIN + 0xffffull) & ~0xffffull : PVR_SHELF_BLOCK;
	struct pvr_shelf_block *block;

	if (shelf->rooms.room[kind].size >= size && shelf->rooms.room[kind].used == 0) {
		return false;           /* it was given one, and nothing fits into that either */
	}
	if ((block = calloc(1, sizeof(*block))) == NULL ||
	    !shelf->gpu->ops->heap_new(shelf->gpu->gpu.impl, (enum pvr_user_heap)kind, size, "pvr-pipelines", &block->bo)) {
		free(block);
		return false;
	}
	block->users = 1;
	shelf->blocks++;
	shelf->bytes += block->bo.size;
	pvr_shelf_leave(shelf, shelf->now[kind]);
	shelf->now[kind] = block;
	shelf->rooms.room[kind] = (struct pvr_room){ .cpu = block->bo.cpu, .gpu = block->bo.gpu, .size = (uint32_t)size };
	return true;
}

static bool
pvr_shelf_uses(const struct pvr_shelf_use *use, const struct pvr_shelf_block *block)
{
	for (unsigned i = 0; i < use->n; i++) {
		if (use->block[i] == block) {
			return true;
		}
	}
	return false;
}

bool
pvr_shelf_again(struct pvr_shelf *shelf, struct pvr_shelf_use *use, enum pvr_result *result, struct pvr_say *say, uint32_t least)
{
	if (*result == PVR_FULL) {
		if (pvr_shelf_change(shelf, say->full, least)) {
			return true;
		}
		*result = pvr_no(say, "no memory for a pipeline");
	}
	for (unsigned kind = 0; *result == PVR_OK && kind < PVR_ROOMS; kind++) {
		struct pvr_shelf_block *block = shelf->now[kind];

		if (block != NULL && !pvr_shelf_uses(use, block)) {
			block->users++;
			use->block[use->n++] = block;
		}
	}
	return false;
}

void
pvr_shelf_drop(struct pvr_shelf *shelf, struct pvr_shelf_use *use)
{
	pthread_mutex_lock(&shelf->lock);
	for (unsigned i = 0; i < use->n; i++) {
		pvr_shelf_leave(shelf, use->block[i]);
	}
	use->n = 0;
	pvr_shelf_sweep(shelf, false);
	pthread_mutex_unlock(&shelf->lock);
}
