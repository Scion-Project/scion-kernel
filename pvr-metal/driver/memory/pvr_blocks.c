/* SPDX-License-Identifier: MIT-0 */
#include "pvr_blocks.h"

#include <stdlib.h>
#include <string.h>

#define PVR_CODE_LEAST  0x1000u         /* bytes: a block of code with less left is not worth keeping */

struct pvr_block {
	struct pvr_block *next;
	struct mm_bo bo;
	uint32_t used;                  /* only code: by passes that had it before */
};

/* How large each is. Most passes are a few draws, and need one of each; what a pass does not write into is not made */
static const uint32_t pvr_block_bytes[PVR_ROOMS] = {
	[PVR_ROOM_GENERAL] = 0x10000, [PVR_ROOM_PROGRAMS] = 0x8000, [PVR_ROOM_SHADERS] = 0x10000, [PVR_ROOM_LISTS] = 0x8000,
	[PVR_ROOM_RECORDS] = PVR_ROOM_LEAST, [PVR_ROOM_STATES] = PVR_ROOM_LEAST,
};

/* Lists, data and states are read from memory again for every job. The core also has a cache of instructions, and nobody was
 * seen to tell it that code has changed: so code is only written where there was none yet, and its blocks are filled up by
 * one pass after the other and then given back to the kernel */
static bool
pvr_block_is_code(enum pvr_room_kind kind)
{
	return kind == PVR_ROOM_SHADERS;
}

void
pvr_blocks_begin(struct pvr_blocks *blocks, struct pvr_gpu *gpu)
{
	*blocks = (struct pvr_blocks){ .gpu = gpu };
	pthread_mutex_init(&blocks->lock, NULL);
}

static void
pvr_block_free(struct pvr_blocks *blocks, struct pvr_block *block)
{
	blocks->gpu->gpu.ops->bo_free(blocks->gpu->gpu.impl, &block->bo);
	free(block);
}

void
pvr_blocks_end(struct pvr_blocks *blocks)
{
	for (unsigned kind = 0; kind < PVR_ROOMS; kind++) {
		while (blocks->kept[kind] != NULL) {
			struct pvr_block *block = blocks->kept[kind];

			blocks->kept[kind] = block->next;
			pvr_block_free(blocks, block);
		}
	}
	pthread_mutex_destroy(&blocks->lock);
}

/* -- for a pass -- */

static struct pvr_block *
pvr_block_new(struct pvr_blocks *blocks, enum pvr_room_kind kind)
{
	struct pvr_block *block;

	pthread_mutex_lock(&blocks->lock);
	if ((block = blocks->kept[kind]) != NULL) {
		blocks->kept[kind] = block->next;
		blocks->n_kept[kind]--;
	} else {
		blocks->made++;
	}
	pthread_mutex_unlock(&blocks->lock);
	if (block != NULL) {
		return block;
	}
	if ((block = calloc(1, sizeof(*block))) != NULL &&
	    !blocks->gpu->ops->heap_new(blocks->gpu->gpu.impl, (enum pvr_user_heap)kind, pvr_block_bytes[kind], "pvr-pass", &block->bo)) {
		free(block);
		return NULL;
	}
	return block;
}

static bool
pvr_blocks_more(struct pvr_blocks *blocks, struct pvr_own *own, enum pvr_room_kind kind)
{
	struct pvr_block *block;

	if (own->block[kind] != NULL && own->rooms.room[kind].used == 0) {
		return false;           /* it was given one, and nothing fits into that either */
	}
	if ((block = pvr_block_new(blocks, kind)) == NULL) {
		return false;
	}
	own->written += own->rooms.room[kind].used - own->started[kind];
	if (own->block[kind] != NULL) {
		own->block[kind]->used = own->rooms.room[kind].used;
	}
	block->next = own->block[kind];
	own->block[kind] = block;
	own->started[kind] = block->used;
	own->rooms.room[kind] = (struct pvr_room){ .cpu = block->bo.cpu, .gpu = block->bo.gpu, .size = pvr_block_bytes[kind], .used = block->used };
	return true;
}

bool
pvr_blocks_again(struct pvr_blocks *blocks, struct pvr_own *own, enum pvr_result *result, struct pvr_say *say)
{
	if (*result == PVR_FULL) {
		if (pvr_blocks_more(blocks, own, say->full)) {
			return true;
		}
		*result = pvr_no(say, "no memory for a pass");
	}
	return false;
}

void *
pvr_blocks_take(struct pvr_blocks *blocks, struct pvr_own *own, enum pvr_room_kind kind, uint32_t bytes, uint32_t align, uint64_t *gpu)
{
	struct pvr_need need = { 0 };
	struct pvr_say say = { 0 };
	enum pvr_result result;

	pvr_need(&need, kind, bytes, align);
	do {
		result = pvr_rooms_have(&own->rooms, &need, &say);
	} while (pvr_blocks_again(blocks, own, &result, &say));
	return result == PVR_OK ? pvr_room_take(&own->rooms, kind, bytes, align, gpu) : NULL;
}

uint64_t
pvr_blocks_written(const struct pvr_own *own)
{
	uint64_t bytes = own->written;

	for (unsigned kind = 0; kind < PVR_ROOMS; kind++) {
		bytes += own->rooms.room[kind].used - own->started[kind];
	}
	return bytes;
}

/* whether passes can still write into it */
static bool
pvr_block_reset(struct pvr_block *block, enum pvr_room_kind kind)
{
	if (!pvr_block_is_code(kind)) {
		block->used = 0;
	}
	return pvr_block_bytes[kind] - block->used >= PVR_CODE_LEAST;
}

void
pvr_blocks_back(struct pvr_blocks *blocks, struct pvr_own *own, bool over)
{
	for (unsigned kind = 0; kind < PVR_ROOMS; kind++) {
		struct pvr_block *block = own->block[kind], *next;

		if (block != NULL) {
			block->used = own->rooms.room[kind].used;
		}
		for (; block != NULL; block = next) {
			bool kept = false;

			next = block->next;
			if (over && pvr_block_reset(block, (enum pvr_room_kind)kind)) {
				pthread_mutex_lock(&blocks->lock);
				if ((kept = blocks->n_kept[kind] < PVR_BLOCKS_KEPT)) {
					block->next = blocks->kept[kind];
					blocks->kept[kind] = block;
					blocks->n_kept[kind]++;
				}
				pthread_mutex_unlock(&blocks->lock);
			}
			if (!kept) {
				pvr_block_free(blocks, block);
			}
		}
	}
	memset(own, 0, sizeof(*own));
}
