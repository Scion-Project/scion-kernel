/* SPDX-License-Identifier: MIT-0 */
/*
 * The samples /dev/hakios-sensors holds for its readers (hakios.sensor_feed.c): a ring in which the oldest sample gives way
 * to the newest when nobody reads, and is counted as lost. Plain C and no lock of its own: its owner has one.
 * tools/sensor-feed-test.sh runs it on a computer.
 */
#ifndef _HAKIOS_SENSOR_QUEUE_H_
#define _HAKIOS_SENSOR_QUEUE_H_

#include <stdbool.h>
#include <stdint.h>

#define SENSOR_QUEUE_SAMPLES    256             /* a power of two: head and tail run on past it and wrap by themselves */

struct sensor_queue {
	struct hakios_sensor_sample at[SENSOR_QUEUE_SAMPLES];
	uint32_t head, tail, lost;
};

static inline bool
sensor_queue_empty(const struct sensor_queue *q)
{
	return q->head == q->tail;
}

/* what was there before is not a new reader's */
static inline void
sensor_queue_clear(struct sensor_queue *q)
{
	q->tail = q->head;
}

static inline void
sensor_queue_put(struct sensor_queue *q, const struct hakios_sensor_sample *s)
{
	if (q->head - q->tail >= SENSOR_QUEUE_SAMPLES) {
		q->tail++;
		q->lost++;
	}
	q->at[q->head++ % SENSOR_QUEUE_SAMPLES] = *s;
}

/* not on an empty one */
static inline struct hakios_sensor_sample
sensor_queue_take(struct sensor_queue *q)
{
	return q->at[q->tail++ % SENSOR_QUEUE_SAMPLES];
}

#endif /* _HAKIOS_SENSOR_QUEUE_H_ */
