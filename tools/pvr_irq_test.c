/* SPDX-License-Identifier: MIT-0 */
/*
 * drivers/gpu/pvr/interrupt/hakios.pvr_irq.h on a computer, against a core whose line is up for as long as a reason is
 * set in its register, and a waiter that sleeps only when nothing came. tools/pvr-irq-test.sh builds and runs it, and
 * again against copies with one mistake in each.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.pvr_irq.h"

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; printf("pvr_irq_test: FAILED line %d: %s\n", __LINE__, #x); } } while (0)

static struct {
	uint32_t status, posted;                /* a clear takes effect when something is read after it */
	uint32_t others;                        /* bits of the register that are not reasons of ours */
	unsigned wrong, clears;
	uint32_t raise_on_clear;                /* the firmware raises these right behind the clear */
} core;

static uint32_t
rd32(void *ctx, uint32_t off)
{
	(void)ctx;
	core.wrong += off != 0xbd0;
	core.status &= ~core.posted;
	core.posted = 0;
	core.status |= core.raise_on_clear * (core.clears != 0);
	core.raise_on_clear *= core.clears == 0;
	return core.status | core.others;
}

static void
wr32(void *ctx, uint32_t off, uint32_t v)
{
	(void)ctx;
	core.wrong += off != 0xbe0 || (v & ~3u) != 0 || v == 0 || v != core.status;
	core.posted = v;
	core.clears++;
}

static const struct pvr_irq_io io = { rd32, wr32, NULL };

int
main(void)
{
	struct pvr_irq irq;

	memset(&irq, 0, sizeof(irq));
	CHECK(!pvr_irq_arrived(&irq));
	for (uint32_t why = 1; why <= 3; why++) {
		core.status = why;
		core.others = 0xfffffff0;
		CHECK(pvr_irq_taken(&irq, &io) == PVR_IRQ_WAKE && core.status == 0 && core.posted == 0);
		CHECK(pvr_irq_arrived(&irq) && !pvr_irq_arrived(&irq));
	}
	/* two before the waiter looks are one look; and none is lost when the count goes round */
	irq.wakes = irq.seen = UINT32_MAX;
	core.status = 1; CHECK(pvr_irq_taken(&irq, &io) == PVR_IRQ_WAKE);
	CHECK(irq.wakes == 0);
	core.status = 2; CHECK(pvr_irq_taken(&irq, &io) == PVR_IRQ_WAKE);
	CHECK(pvr_irq_arrived(&irq) && !pvr_irq_arrived(&irq));
	/* one raised behind the clear stays up, and is the next */
	core.clears = 0; core.raise_on_clear = 2; core.status = 1;
	CHECK(pvr_irq_taken(&irq, &io) == PVR_IRQ_WAKE && core.status == 2);
	CHECK(pvr_irq_arrived(&irq) && pvr_irq_taken(&irq, &io) == PVR_IRQ_WAKE && pvr_irq_arrived(&irq) && core.status == 0);
	/* a line that is up for nothing: borne with for a while, nobody woken, given up; the count starts again with a real one */
	core.clears = 0;
	for (unsigned i = 1; i < PVR_IRQ_STRAYS; i++) {
		CHECK(pvr_irq_taken(&irq, &io) == PVR_IRQ_NOTHING);
	}
	core.status = 1; CHECK(pvr_irq_taken(&irq, &io) == PVR_IRQ_WAKE && pvr_irq_arrived(&irq));
	for (unsigned i = 1; i < PVR_IRQ_STRAYS; i++) {
		CHECK(pvr_irq_taken(&irq, &io) == PVR_IRQ_NOTHING);
	}
	CHECK(pvr_irq_taken(&irq, &io) == PVR_IRQ_GIVE_UP && !pvr_irq_arrived(&irq) && core.clears == 1);
	CHECK(core.wrong == 0);
	printf("pvr_irq_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
