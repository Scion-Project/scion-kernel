/* SPDX-License-Identifier: MIT-0 */
/*
 * Memory for what lives as long as a pipeline: shaders, what starts them, the records of fragment shaders. Pipelines are
 * made on several threads and written one behind the other into blocks; a block goes when the last pipeline in it has
 * gone and no pass can know it any more.
 */
#ifndef PVR_SHELF_H
#define PVR_SHELF_H

#include <pthread.h>

#include "pvr_gpu.h"
#include "pvr_room.h"
#include "pvr_turns.h"

#define PVR_SHELF_BLOCK 0x10000u        /* bytes asked of the kernel at a time, or as many as one thing needs */
#define PVR_SHELF_USES  24u             /* two shaders and a pipeline: three calls, each with one block of each kind */

struct pvr_shelf_block;

struct pvr_shelf {
	pthread_mutex_t lock;
	struct pvr_gpu *gpu;
	struct pvr_turns *turns;
	struct pvr_rooms rooms;                         /* the free rest of now[] */
	struct pvr_shelf_block *now[PVR_ROOMS];
	struct pvr_shelf_block *dropped;                /* nobody's, but a pass may still read them */
	unsigned blocks;
	uint64_t bytes;
};

/* the blocks something was put into */
struct pvr_shelf_use {
	struct pvr_shelf_block *block[PVR_SHELF_USES];
	unsigned n;
};

void pvr_shelf_begin(struct pvr_shelf *shelf, struct pvr_gpu *gpu, struct pvr_turns *turns);
void pvr_shelf_end(struct pvr_shelf *shelf);

/* Between open and close shelf->rooms is this thread's, for what makes shaders and pipelines (stream/pvr_pipeline.h) */
void pvr_shelf_open(struct pvr_shelf *shelf);
void pvr_shelf_close(struct pvr_shelf *shelf);
/* Behind such a call: true when it has to be made again, a room was full and is a new one now. Else *result is PVR_OK, and
 * `use` has the blocks, or PVR_NO, and say->why has the reason. least: the most bytes the call puts into one room */
bool pvr_shelf_again(struct pvr_shelf *shelf, struct pvr_shelf_use *use, enum pvr_result *result, struct pvr_say *say, uint32_t least);
void pvr_shelf_drop(struct pvr_shelf *shelf, struct pvr_shelf_use *use);

#endif /* PVR_SHELF_H */
