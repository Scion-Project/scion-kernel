/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's hardware watchdog: a kernel that hangs restarts the phone by itself, where today someone has to hold
 * Power. For an image run from RAM (fastboot boot) that restart is into Android. The Tensor G5 has two of these blocks for
 * its cores; this is the second ("watchdog_cl1", 0x200C5000), whose end has the SoC restarted by its debug controller (the
 * GDMC). The first one's end is an interrupt to EL3, and is left alone. The boot shim (scion-soc-lga) stops both before
 * the kernel starts, and with scion.wdt=N on its own command line starts this one again with N seconds: a hang before
 * this file runs is caught by that, and this file then takes it over with its own time. Without lga_wdt= nothing feeds
 * it, and the run ends after the N seconds. The block itself is plain C beside
 * this file (hakios.google_wdt.h), run on a computer (tools/google-wdt-test.sh).
 *
 *   lga_wdt=N        armed for N seconds (10 to 100) before the drivers that start in EARLY_BOOT, and fed every N/4
 *   lga_wdt_test=1   ... and never fed: the phone has to restart after N seconds. How it is proved on a phone
 * Nothing is touched without lga_wdt=.
 *
 * It is fed from a thread call, so it needs the timer's interrupt and the scheduler to work, not only one core. What it
 * does not see: a hang of user space alone. What it also ends: a panic told to stay on the screen (lga_restart_panic=0),
 * and a stop in the debugger, each after at most N seconds. A sleep of the whole SoC would have to stop it first; this
 * kernel has none on this board yet.
 *
 * Not run on a phone, nor in QEMU, which has no such block. Not known: whether the log in RAM (ramoops) lives through this
 * reset as it does through PSCI's.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.google_wdt.h"

#define WDT1_PA         0x200c5000ULL
#define WDT_SIZE        0x1000

static vm_offset_t wdt_va;
static thread_call_t feed_call;
static uint32_t seconds;

static uint32_t
wdt_rd(void *ctx __unused, uint32_t off)
{
	return *(volatile uint32_t *)(wdt_va + off);
}

static void
wdt_wr(void *ctx __unused, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(wdt_va + off) = v;
}

static struct gwdt wdt = { .rd = wdt_rd, .wr = wdt_wr };

static void
feed_later(void)
{
	uint64_t deadline;

	clock_interval_to_deadline(seconds * 1000 / 4, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(feed_call, deadline);
}

static void
feed(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	gwdt_feed(&wdt);
	feed_later();
}

__startup_func
static void
lga_wdt_init(void)
{
	uint32_t test = 0;
	const char *why;

	if (!PE_parse_boot_argn("lga_wdt", &seconds, sizeof(seconds)) || seconds == 0) {
		return;
	}
	(void)PE_parse_boot_argn("lga_wdt_test", &test, sizeof(test));
	/* the call first: a watchdog nobody can feed is not to be armed */
	feed_call = thread_call_allocate(feed, NULL);
	wdt_va = ml_io_map((vm_offset_t)WDT1_PA, WDT_SIZE);
	if (feed_call == NULL || wdt_va == 0) {
		say("lga_wdt: no call to feed it with, or no mapping of the block: not armed\n");
		return;
	}
	why = gwdt_arm(&wdt, seconds);
	if (why != NULL) {
		say("lga_wdt: lga_wdt=%u (%u to %u): %s: not armed\n", seconds, GWDT_MIN_S, GWDT_MAX_S, why);
		return;
	}
	say("lga_wdt: armed: a hang of %u s restarts the phone%s\n", seconds, test ? "; lga_wdt_test: it is not fed" : "");
	if (test == 0) {
		feed_later();
	}
}
STARTUP(EARLY_BOOT, STARTUP_RANK_FIRST, lga_wdt_init);
