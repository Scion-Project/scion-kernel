/* SPDX-License-Identifier: MIT-0 */
/*
 * Memory a pass writes its lists into. It comes in blocks, one of each kind at a time (stream/pvr_room.h), and goes back
 * when the GPU is through with the pass: the next passes write the same blocks, and a frame like the one before it asks
 * the kernel for nothing (but for code, see pvr_blocks.c: a block for some eighty passes).
 */
#ifndef PVR_BLOCKS_H
#define PVR_BLOCKS_H

#include <pthread.h>

#include "pvr_gpu.h"
#include "pvr_room.h"

#define PVR_BLOCKS_KEPT 64u     /* of each kind while no pass has them; more goes back to the kernel */

struct pvr_block;

struct pvr_blocks {
	pthread_mutex_t lock;
	struct pvr_gpu *gpu;
	struct pvr_block *kept[PVR_ROOMS];
	unsigned n_kept[PVR_ROOMS];
	unsigned made;                  /* ever */
};

/* a pass's: zeros to start with */
struct pvr_own {
	struct pvr_rooms rooms;         /* what is free in the newest block of each kind */
	struct pvr_block *block[PVR_ROOMS];
	uint32_t started[PVR_ROOMS];    /* ... and what others had written into that already */
	uint64_t written;               /* bytes, in the blocks before those */
};

void pvr_blocks_begin(struct pvr_blocks *blocks, struct pvr_gpu *gpu);
void pvr_blocks_end(struct pvr_blocks *blocks);
/* Behind a call that writes into own->rooms: true when it has to be made again, a room was full and is a new one now. Else
 * *result is PVR_OK, or PVR_NO and say->why has the reason */
bool pvr_blocks_again(struct pvr_blocks *blocks, struct pvr_own *own, enum pvr_result *result, struct pvr_say *say);
/* `bytes`, up to PVR_ROOM_LEAST less the alignment, of one kind. NULL: no memory */
void *pvr_blocks_take(struct pvr_blocks *blocks, struct pvr_own *own, enum pvr_room_kind kind, uint32_t bytes, uint32_t align, uint64_t *gpu);
/* how many bytes the pass has written so far */
uint64_t pvr_blocks_written(const struct pvr_own *own);
/* over: the GPU is through with them, and well; else they are the kernel's, which knows when nobody uses them any more */
void pvr_blocks_back(struct pvr_blocks *blocks, struct pvr_own *own, bool over);

#endif /* PVR_BLOCKS_H */
