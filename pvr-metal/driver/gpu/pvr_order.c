/* SPDX-License-Identifier: MIT-0 */
#include "pvr_order.h"

#include <string.h>

void
pvr_order_begin(struct pvr_order *order)
{
	memset(order, 0, sizeof(*order));
	pthread_mutex_init(&order->lock, NULL);
}

void
pvr_order_end(struct pvr_order *order)
{
	pthread_mutex_destroy(&order->lock);
}

static bool
pvr_past_is_in_the_way(const struct pvr_past *past, const struct pvr_ranges *uses)
{
	if (past->all || uses->all) {
		return past->n != 0 || past->all;
	}
	for (unsigned i = 0; i < uses->n; i++) {
		const struct mm_range *r = &uses->range[i];

		for (unsigned k = 0; k < past->n; k++) {
			if ((r->written || past->range[k].written) && r->gpu < past->range[k].to && past->range[k].from < r->gpu + r->size) {
				return true;
			}
		}
	}
	return false;
}

/* the newest job of a queue that has to be through before anything with `uses` begins; 0: none */
static uint64_t
pvr_order_newest(const struct pvr_order *order, enum pvr_user_queue queue, uint64_t over, const struct pvr_ranges *uses)
{
	uint64_t place = order->last[queue];

	if (uses->n == 0 && !uses->all) {
		return 0;
	}
	for (unsigned i = 0; i < PVR_ORDER_JOBS && place > over; i++, place--) {
		const struct pvr_past *past = &order->past[queue][place % PVR_ORDER_JOBS];

		/* one that is not written down could be anything */
		if (past->place != place || pvr_past_is_in_the_way(past, uses)) {
			return PVR_USER_JOB(queue, place);
		}
	}
	return place > over ? PVR_USER_JOB(queue, place) : 0;
}

void
pvr_order_before(struct pvr_order *order, struct pvr_work *work, const uint64_t over[PVR_USER_QUEUES])
{
	struct pvr_user_job *job = &work->job;
	const bool picture = job->queue == PVR_USER_PICTURES;
	const struct pvr_ranges *first = picture ? &work->early : &work->uses;
	unsigned n = 0;

	pthread_mutex_lock(&order->lock);
	memset(&job->vertices, 0, sizeof(job->vertices));
	memset(&job->pixels, 0, sizeof(job->pixels));
	for (unsigned queue = 0; queue < PVR_USER_QUEUES; queue++) {
		const uint64_t before = pvr_order_newest(order, (enum pvr_user_queue)queue, over[queue], first);

		if (before != 0) {
			job->vertices.job[n++] = before;
		}
	}
	/* pictures are coloured one after the other anyway */
	if (picture) {
		job->pixels.job[0] = pvr_order_newest(order, PVR_USER_COMPUTE, over[PVR_USER_COMPUTE], &work->uses);
	}
}

void
pvr_order_behind(struct pvr_order *order, const struct pvr_work *work, uint64_t number)
{
	const uint64_t place = PVR_USER_JOB_PLACE(number);
	const struct pvr_ranges *uses = &work->uses;
	struct pvr_past *past;

	if (number != 0) {
		past = &order->past[work->job.queue][place % PVR_ORDER_JOBS];
		past->place = place;
		past->all = uses->all || uses->n > PVR_ORDER_RANGES;
		past->n = past->all ? 0 : uses->n;
		for (unsigned i = 0; i < past->n; i++) {
			past->range[i].from = uses->range[i].gpu;
			past->range[i].to = uses->range[i].gpu + uses->range[i].size;
			past->range[i].written = uses->range[i].written;
		}
		order->last[work->job.queue] = place;
	}
	pthread_mutex_unlock(&order->lock);
}
