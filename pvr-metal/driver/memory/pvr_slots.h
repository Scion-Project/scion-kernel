/* SPDX-License-Identifier: MIT-0 */
/*
 * Small pieces of one heap, all as large as a texture's state: what shaders name by a handle has to be in the heap of
 * states, and comes and goes with textures and samplers. Any thread can take one and give it back; it is nobody else's
 * until the passes that were there have gone. An image has several, next to each other (PVR_IMAGE_HANDLES).
 */
#ifndef PVR_SLOTS_H
#define PVR_SLOTS_H

#include <pthread.h>

#include "pvr_gpu.h"
#include "pvr_turns.h"

#define PVR_SLOT_BYTES  32u
#define PVR_SLOT_BLOCK  0x10000u        /* bytes asked of the kernel at a time */
#define PVR_BLOCK_SLOTS (PVR_SLOT_BLOCK / PVR_SLOT_BYTES)

struct pvr_slot_block;

struct pvr_slots {
	pthread_mutex_t lock;
	struct pvr_gpu *gpu;
	struct pvr_turns *turns;
	struct pvr_slot_block *blocks;
	unsigned n_blocks, used;
};

/* words == NULL: there is none */
struct pvr_slot {
	struct pvr_slot_block *block;
	uint32_t *words;                /* written, never read */
	uint64_t gpu;
	unsigned count;                 /* one behind the other */
};

void pvr_slots_begin(struct pvr_slots *slots, struct pvr_gpu *gpu, struct pvr_turns *turns);
void pvr_slots_end(struct pvr_slots *slots);
/* `count` next to each other, 1 to PVR_SLOTS_IN_A_ROW. false: no memory, and the error is set */
#define PVR_SLOTS_IN_A_ROW  16u
bool pvr_slot_take(struct pvr_slots *slots, unsigned count, struct pvr_slot *slot);
void pvr_slot_give(struct pvr_slots *slots, struct pvr_slot *slot);

#endif /* PVR_SLOTS_H */
