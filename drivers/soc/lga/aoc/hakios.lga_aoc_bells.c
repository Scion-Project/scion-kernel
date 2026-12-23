/* SPDX-License-Identifier: MIT-0 */
/*
 * The doorbells between the Pixel 10's CPU and its always-on core (the AoC): twenty of Google's mailbox blocks, used
 * without a message. A write to one of them says "look at the shared memory" to the other side; which service is meant
 * follows from which bell it was. The last one says that the firmware has crashed.
 *
 *   0x0b4a0000 + n * 0x1000   block n, version 2, message size 0 (dtb1.dts, the nodes the AoC's "mboxes" names); its
 *                             interrupt is SPI n, level, high
 *   the registers             hakios.mba_q.h
 *
 * An interrupt only means "look again": the handler clears the block's event, remembers the bell and wakes the driver's
 * thread. A line that stays up with nothing behind it is held back, and one that cannot be had is looked at every 2 ms.
 *
 * Not yet run on a phone.
 */
#include <stdbool.h>
#include <stdint.h>
#include <kern/clock.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <machine/atomic.h>
#include <machine/machine_routines.h>
#include <mach/mach_types.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.gic.h"
#include "hakios.mba_q.h"
#include "hakios.lga_aoc_internal.h"

#define BELLS_PA                0x0b4a0000ULL
#define BELLS_SIZE              (AOC_BELLS * 0x1000u)
#define BELL_INTID(n)           (32u + (n))             /* SPI n */
#define STRAYS_MOST             1000u                   /* in a row, before a line is held back */
#define LOOK_MS                 2                       /* without interrupts */

static vm_offset_t bells_va;
static uint32_t rang;                                   /* a bit a bell */
static uint32_t kicked;
static uint32_t strays[AOC_BELLS];
static uint32_t attached, held;                         /* a bit a bell; held back: looked at like one never attached */

static uint32_t
bell_rd(uint32_t bell, uint32_t off)
{
	return ml_io_read32(bells_va + bell * 0x1000 + off);
}

static void
bell_wr(uint32_t bell, uint32_t off, uint32_t v)
{
	ml_io_write32(bells_va + bell * 0x1000 + off, v);
}

const char *
lga_aoc_bells_map(void)
{
	if (bells_va == 0) {
		bells_va = ml_io_map((vm_offset_t)BELLS_PA, BELLS_SIZE);
	}
	return bells_va != 0 ? NULL : "no mapping of the doorbells";
}

void
lga_aoc_bells_say(void)
{
	uint32_t events = 0, waiting = 0;

	for (uint32_t i = 0; i < AOC_BELLS; i++) {
		events |= (bell_rd(i, MBA_STATUS) & (MBA_STATUS_MSG | MBA_STATUS_ACK)) != 0 ? 1u << i : 0;
		waiting |= bell_rd(i, MBA_OUTSTANDING) != 0 ? 1u << i : 0;
	}
	say("lga_aoc: doorbells: first config %x, with events %05x, rung and not heard %05x\n", bell_rd(0, MBA_CONFIG), events, waiting);
}

/* the bell's event taken; true if there was one */
static bool
bell_take(uint32_t bell)
{
	uint32_t status = bell_rd(bell, MBA_STATUS) & (MBA_STATUS_MSG | MBA_STATUS_ACK);

	if (status != 0) {
		bell_wr(bell, MBA_STATUS, status);
	}
	return (status & MBA_STATUS_MSG) != 0;
}

static void
bell_arrived(void *context __unused, uint32_t intid)
{
	uint32_t bell = intid - BELL_INTID(0);

	if (bell_take(bell)) {
		strays[bell] = 0;
		os_atomic_or(&rang, 1u << bell, release);
		thread_wakeup((event_t)&rang);
	} else if (++strays[bell] >= STRAYS_MOST) {
		gic_v3_spi_mask(intid);
		os_atomic_or(&held, 1u << bell, relaxed);
	}
}

void
lga_aoc_bells_open(void)
{
	os_atomic_store(&rang, 0, relaxed);
	os_atomic_store(&held, 0, relaxed);
	for (uint32_t i = 0; i < AOC_BELLS; i++) {
		strays[i] = 0;
		/* it acknowledges by itself; only the other side's rings are events here */
		bell_wr(i, MBA_CONFIG, (bell_rd(i, MBA_CONFIG) & ~MBA_CONFIG_ACK) | MBA_CONFIG_AUTO_ACK | MBA_CONFIG_MSG);
		(void)bell_take(i);
		if ((attached & (1u << i)) == 0 && gic_v3_spi_attach(BELL_INTID(i), false, bell_arrived, NULL) == KERN_SUCCESS) {
			attached |= 1u << i;
		}
	}
	if (attached != (1u << AOC_BELLS) - 1) {
		say("lga_aoc: doorbells without an interrupt: %05x of %05x are looked at every %u ms\n",
		    ((1u << AOC_BELLS) - 1) & ~attached, (1u << AOC_BELLS) - 1, LOOK_MS);
	}
}

void
lga_aoc_bells_close(void)
{
	for (uint32_t i = 0; i < AOC_BELLS; i++) {
		bell_wr(i, MBA_CONFIG, bell_rd(i, MBA_CONFIG) & ~(MBA_CONFIG_ACK | MBA_CONFIG_MSG));
		if ((attached & (1u << i)) != 0) {
			gic_v3_spi_detach(BELL_INTID(i));
		}
		(void)bell_take(i);
	}
	if (os_atomic_load(&held, relaxed) != 0) {
		say("lga_aoc: doorbells whose line was up with nothing behind it: %05x\n", os_atomic_load(&held, relaxed));
	}
	attached = 0;
}

void
lga_aoc_bell_ring(uint32_t bell)
{
	if (bell < AOC_BELLS) {
		AOC_ORDER();                            /* the memory before the bell */
		bell_wr(bell, MBA_TRIGGER, 1);
	}
}

void
lga_aoc_bells_kick(void)
{
	os_atomic_store(&kicked, 1, release);
	thread_wakeup((event_t)&rang);
}

/* bells without an interrupt of their own */
static void
bells_look(uint32_t which)
{
	for (uint32_t i = 0; i < AOC_BELLS; i++) {
		if ((which & (1u << i)) != 0 && bell_take(i)) {
			os_atomic_or(&rang, 1u << i, release);
		}
	}
}

uint32_t
lga_aoc_bells_wait(uint32_t ms)
{
	uint32_t blind, part, bells;

	for (;;) {
		blind = ((1u << AOC_BELLS) - 1) & (~attached | os_atomic_load(&held, relaxed));
		bells_look(blind);
		part = blind != 0 && ms > LOOK_MS ? LOOK_MS : ms;
		if (part != 0) {
			assert_wait_timeout((event_t)&rang, THREAD_UNINT, part, NSEC_PER_MSEC);
			if (os_atomic_load(&rang, acquire) != 0 || os_atomic_load(&kicked, acquire) != 0) {
				thread_wakeup((event_t)&rang);  /* it came between the look and the wait */
			}
			thread_block(THREAD_CONTINUE_NULL);
		}
		ms -= part;
		bells = os_atomic_xchg(&rang, 0, acquire);
		if (os_atomic_xchg(&kicked, 0, acquire) != 0 || bells != 0 || ms == 0) {
			return bells;
		}
	}
}
