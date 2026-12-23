/* SPDX-License-Identifier: MIT-0 */
/*
 * When something passes may still read can be used for something else. Passes come and go all the time and there may never
 * be a moment without one, so they are counted in turns: once every pass that was there when a thing was dropped has
 * gone, its turn is over, whatever else began meanwhile.
 */
#ifndef PVR_TURNS_H
#define PVR_TURNS_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

struct pvr_turns {
	pthread_mutex_t lock;
	uint64_t now;                   /* never less than 2, so that a turn of 0 is long over */
	unsigned alive[2];              /* passes that began in this turn, and in the one before it */
};

void pvr_turns_begin(struct pvr_turns *turns);
void pvr_turns_end(struct pvr_turns *turns);
/* a pass begins: the turn it has to leave again when the GPU is through with it */
uint64_t pvr_turn_enter(struct pvr_turns *turns);
void pvr_turn_leave(struct pvr_turns *turns, uint64_t turn);
/* the turn something is dropped in; and whether all who knew it have gone since */
uint64_t pvr_turn_now(struct pvr_turns *turns);
bool pvr_turn_over(struct pvr_turns *turns, uint64_t turn);

#endif /* PVR_TURNS_H */
