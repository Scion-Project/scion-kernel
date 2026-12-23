/* SPDX-License-Identifier: MIT-0 */
/*
 * Memory for what lives as long as a pipeline: shaders, what starts them, the records of fragment shaders. Pipelines are
 * made on several threads and written one behind the other into blocks; a block goes when the last pipeline in it has gone.
 */
#ifndef PVR_SHELF_H
#define PVR_SHELF_H

#include <pthread.h>

#include "pvr_gpu.h"
#include "pvr_room.h"

struct pvr_shelf_block;

struct pvr_shelf {
	pthread_mutex_t lock;
	struct pvr_gpu *gpu;
	struct pvr_rooms rooms;
	struct pvr_shelf_block *now[PVR_ROOMS];         /* the block each room is */
	unsigned blocks;
	uint64_t bytes;
};

/* the blocks something was put into */
struct pvr_shelf_use {
	struct pvr_shelf_block **block;
	unsigned n;
};

void pvr_shelf_begin(struct pvr_shelf *shelf, struct pvr_gpu *gpu);
void pvr_shelf_end(struct pvr_shelf *shelf);

/* Between open and close shelf->rooms is this thread's to write into (pvr_shader_place() and the like) */
void pvr_shelf_open(struct pvr_shelf *shelf);
/* Behind a call that said `result`. True: a room was full, there is another one, and the call has to be made again. False
 * and *result is PVR_OK: it is done. False and PVR_NO: the error is set. least: what the largest thing to put takes */
bool pvr_shelf_again(struct pvr_shelf *shelf, enum pvr_result *result, const struct pvr_say *say, uint32_t least);
/* the blocks that are in use now are the caller's too, until it drops them. Before every call that puts something */
bool pvr_shelf_hold(struct pvr_shelf *shelf, struct pvr_shelf_use *use);
void pvr_shelf_close(struct pvr_shelf *shelf);
void pvr_shelf_drop(struct pvr_shelf *shelf, struct pvr_shelf_use *use);

#endif /* PVR_SHELF_H */
