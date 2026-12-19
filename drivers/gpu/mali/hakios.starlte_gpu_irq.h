/* SPDX-License-Identifier: MIT-0 */
/*
 * IRQ-wait race classification and polling-to-IRQ recovery state machine for Starlte GPU queue.
 * Plain C over nanosecond timestamps, no kernel: bsd/dev/starlte_gpu.c includes it and
 * tools/starlte_gpu_irq_test.c tests it on a host.
 *
 * A chain finishing right as the sleep deadline expires causes thread_block() to return
 * THREAD_TIMED_OUT while sgu_irq_handler() still fires and increments sgu_irq_n. Treating that
 * timer-vs-IRQ race as a delivered interrupt instead of a miss prevents spurious permanent
 * fallback to polling. If genuine misses ever trigger polling, exponential backoff probes
 * re-arm IRQ mode and recover instead of remaining stuck in polling for the whole boot.
 */
#ifndef HAKIOS_STARLTE_GPU_IRQ_H
#define HAKIOS_STARLTE_GPU_IRQ_H

#include <stdint.h>

#define SGU_IRQ_MISS_LIMIT      16u
#define SGU_IRQ_STABLE_WAKES    8u
#define SGU_IRQ_MAX_RECOVERS    8u
#define SGU_IRQ_RECOVER_BASE_NS 2000000000ULL
#define SGU_IRQ_RECOVER_MAX_NS  60000000000ULL

enum {
	SGU_WAIT_IRQ = 0,       /* woken by interrupt or handler ran during timeout race */
	SGU_WAIT_NAP = 1,       /* timed out with chain still running */
	SGU_WAIT_MISSED = 2,    /* timed out, chain done, interrupt did not increment */
	SGU_WAIT_LOST = 3,      /* miss limit hit: transitioned to polling with backoff */
};

struct sgu_irq_state {
	uint8_t attached;
	uint8_t live;
	uint8_t recovering;
	uint8_t given_up;
	uint32_t missed_run;
	uint32_t stable_wakes;
	uint32_t err_recovers;
	uint32_t recovers;
	uint32_t raced_total;
	uint64_t fallback_ns;
	uint64_t backoff_ns;
};

static inline void
sgu_irq_state_init(struct sgu_irq_state *s, int attached)
{
	*s = (struct sgu_irq_state){
		.attached = attached ? 1u : 0u,
		.live = attached ? 1u : 0u,
		.backoff_ns = SGU_IRQ_RECOVER_BASE_NS,
	};
}

static inline void
sgu_irq_record_armed(struct sgu_irq_state *s)
{
	s->missed_run = 0;
}

static inline void
sgu_irq_mark_healthy(struct sgu_irq_state *s)
{
	s->missed_run = 0;
	if (s->stable_wakes < SGU_IRQ_STABLE_WAKES) {
		s->stable_wakes++;
	}
	if (s->stable_wakes >= SGU_IRQ_STABLE_WAKES) {
		s->recovering = 0;
		s->err_recovers = 0;
		s->backoff_ns = SGU_IRQ_RECOVER_BASE_NS;
	}
}

/*
 * Classify a sleep in sgu_irq_wait() once masks are cleared and writes have landed.
 * `woke_awakened`: thread_block returned THREAD_AWAKENED.
 * `irq_advanced`: sgu_irq_n changed while armed or draining timeout.
 * `pending`: JOB/MMU/GPU raw pending bits read BEFORE disabling masks on timeout.
 */
static inline int
sgu_irq_on_wait(struct sgu_irq_state *s, int woke_awakened, int irq_advanced, int pending, uint64_t now_ns)
{
	if (woke_awakened) {
		sgu_irq_mark_healthy(s);
		return SGU_WAIT_IRQ;
	}
	if (irq_advanced) {
		s->raced_total++;
		sgu_irq_mark_healthy(s);
		return pending ? SGU_WAIT_IRQ : SGU_WAIT_NAP;
	}
	if (!pending) {
		return SGU_WAIT_NAP;
	}
	s->stable_wakes = 0;
	if (++s->missed_run >= SGU_IRQ_MISS_LIMIT) {
		s->live = 0;
		s->fallback_ns = now_ns;
		if (s->recovering) {
			if (++s->err_recovers > SGU_IRQ_MAX_RECOVERS) {
				s->given_up = 1;
			} else {
				uint64_t next = s->backoff_ns << 1;
				s->backoff_ns = next > SGU_IRQ_RECOVER_MAX_NS ? SGU_IRQ_RECOVER_MAX_NS : next;
			}
		}
		return SGU_WAIT_LOST;
	}
	return SGU_WAIT_MISSED;
}

/* Polling mode check: returns 1 when cooldown elapsed and IRQ mode should be re-armed. */
static inline int
sgu_irq_should_recover(struct sgu_irq_state *s, uint64_t now_ns)
{
	if (!s->attached || s->live || s->given_up) {
		return 0;
	}
	if (now_ns < s->fallback_ns || now_ns - s->fallback_ns < s->backoff_ns) {
		return 0;
	}
	s->live = 1;
	s->missed_run = 0;
	s->stable_wakes = 0;
	s->recovering = 1;
	s->recovers++;
	return 1;
}

#endif
