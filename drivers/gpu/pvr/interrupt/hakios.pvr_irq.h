/* SPDX-License-Identifier: MIT-0 */
/*
 * The one interrupt a PowerVR core's firmware raises for this side: it wrote something this side may be waiting for (a
 * job's number, an answer, a message). It does not say what, so whoever waits looks again. Plain C with no kernel
 * headers (tools/pvr_irq_test.c, tools/pvr-irq-test.sh).
 *
 *   pvr_irq_taken()      in interrupt context: the line quieted, and whether to wake the waiter or give the line up
 *   pvr_irq_arrived()    by the one that waits, before it sleeps: has one come since it was last asked?
 *
 * The core keeps two reasons in one register and takes them back by the same bits in another. The line is a level:
 * unless they are taken back it stays up for good, and one that stays up with neither of them set is not the
 * firmware's to lower. After PVR_IRQ_STRAYS of those in a row it is given up, and the waiter's own clock is all
 * there is, as before.
 *
 * Sources: the register numbers of Imagination's rgx_cr_defs_km.h (RGX_CR_IRQ_OS0_EVENT_*), facts only.
 */
#ifndef _HAKIOS_PVR_IRQ_H_
#define _HAKIOS_PVR_IRQ_H_

#include <stdbool.h>
#include <stdint.h>

#define PVR_CR_IRQ_STATUS       0x0bd0u
#define PVR_CR_IRQ_CLEAR        0x0be0u
#define PVR_IRQ_ANY             0x3u
#define PVR_IRQ_STRAYS          64u

struct pvr_irq_io {
	uint32_t (*rd32)(void *ctx, uint32_t off);
	void (*wr32)(void *ctx, uint32_t off, uint32_t v);
	void *ctx;
};

struct pvr_irq {
	uint32_t wakes;                         /* the firmware's, so far: written in interrupt context only */
	uint32_t seen;                          /* ... and how many of them the waiter knows of: the waiter's */
	uint32_t strays;                        /* in a row, with nothing behind them */
};

enum pvr_irq_answer {
	PVR_IRQ_NOTHING,
	PVR_IRQ_WAKE,
	PVR_IRQ_GIVE_UP,                        /* mask the line: it does not go down */
};

static inline enum pvr_irq_answer
pvr_irq_taken(struct pvr_irq *irq, const struct pvr_irq_io *io)
{
	const uint32_t why = io->rd32(io->ctx, PVR_CR_IRQ_STATUS) & PVR_IRQ_ANY;

	if (why == 0) {
		return ++irq->strays < PVR_IRQ_STRAYS ? PVR_IRQ_NOTHING : PVR_IRQ_GIVE_UP;
	}
	irq->strays = 0;
	/* taken back before anybody looks: one raised after this is a new one, and nothing is missed between the two */
	io->wr32(io->ctx, PVR_CR_IRQ_CLEAR, why);
	(void)io->rd32(io->ctx, PVR_CR_IRQ_STATUS);     /* the write has arrived: else the line is still up at its end */
	__atomic_add_fetch(&irq->wakes, 1, __ATOMIC_RELEASE);
	return PVR_IRQ_WAKE;
}

static inline bool
pvr_irq_arrived(struct pvr_irq *irq)
{
	const uint32_t wakes = __atomic_load_n(&irq->wakes, __ATOMIC_ACQUIRE);
	const bool news = wakes != irq->seen;

	irq->seen = wakes;
	return news;
}

#endif /* _HAKIOS_PVR_IRQ_H_ */
