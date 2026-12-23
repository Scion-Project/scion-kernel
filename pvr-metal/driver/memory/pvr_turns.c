/* SPDX-License-Identifier: MIT-0 */
#include "pvr_turns.h"

void
pvr_turns_begin(struct pvr_turns *turns)
{
	*turns = (struct pvr_turns){ .now = 2 };
	pthread_mutex_init(&turns->lock, NULL);
}

void
pvr_turns_end(struct pvr_turns *turns)
{
	pthread_mutex_destroy(&turns->lock);
}

uint64_t
pvr_turn_enter(struct pvr_turns *turns)
{
	uint64_t now;

	pthread_mutex_lock(&turns->lock);
	now = turns->now;
	turns->alive[now % 2]++;
	pthread_mutex_unlock(&turns->lock);
	return now;
}

void
pvr_turn_leave(struct pvr_turns *turns, uint64_t turn)
{
	pthread_mutex_lock(&turns->lock);
	turns->alive[turn % 2]--;
	pthread_mutex_unlock(&turns->lock);
}

uint64_t
pvr_turn_now(struct pvr_turns *turns)
{
	uint64_t now;

	pthread_mutex_lock(&turns->lock);
	now = turns->now;
	pthread_mutex_unlock(&turns->lock);
	return now;
}

/* The next turn takes the counter of the one before this: only when that is empty. Two turns on, nobody of `turn` is left */
bool
pvr_turn_over(struct pvr_turns *turns, uint64_t turn)
{
	bool over;

	pthread_mutex_lock(&turns->lock);
	while (turns->now < turn + 2 && turns->alive[(turns->now + 1) % 2] == 0) {
		turns->now++;
	}
	over = turns->now >= turn + 2;
	pthread_mutex_unlock(&turns->lock);
	return over;
}
