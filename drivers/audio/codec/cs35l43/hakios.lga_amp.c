/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's two speaker amplifiers, Cirrus Logic's CS35L43, over their control bus: SPI bus 18, the left one on
 * its first select and the right one on its second, with one reset for both (lsion pad 6, low is reset). The chip is
 * plain C beside this file (hakios.cs35l43.h: which writes are ever made, and the caps on gain and volume), run on a
 * computer against a model (tools/cs35l43-test.sh). This file is where the chips are on this phone, and what is done
 * with them. The bus and the pads are asked of hakios.lga_spi.c and hakios.lga_gpio.c, so lga_cpm=3, lga_gpio=2 and
 * lga_spi=3 have to be there too.
 *
 * The samples and the bit clock come to the amplifiers on a port only the SoC's always-on core (AoC) can drive. Whoever
 * makes it do so (../../aoc/hakios.lga_sound.c) turns the amplifiers on and off through hakios.lga_amp.h. What can be learnt
 * without it is whether the chips have power, answer, keep what they are told, and what they say about their port:
 *
 *   lga_amp=1   a look: out of reset, each chip's ID, revision and state read and said
 *   lga_amp=2   ... then set up as they would be for playing (48 kHz, two channels, 6.144 MHz), off and muted, every
 *               register read back
 *   lga_amp=3   ... then each asked to turn on, muted. Without a bit clock it has to refuse; if it does not, the port has
 *               a clock, and that is said. The volume stays at silence
 * Nothing is touched without lga_amp= or a caller. However it ends, the reset is low again at the end and both are silent.
 *
 * The rails are not touched: the chips' 1.8 V is one the display has too, and their other supply is the battery's.
 * "Nothing answers" in the log means one of them, the reset, or the pads.
 *
 * Sources: the phone's stock device tree, Google's factory image CP3A.261005.005 (two "cirrus,cs35l43" on the bus of
 * 0x0db13000, their selects, the reset and the interrupt's pad, the names with "R" on the second); hakios.cs35l43.h
 * for the chip; the 2 ms of the reset and the port's format are facts read from Google's GPL-2.0 drivers. That the
 * left one plays slot 0 and the right one slot 1 was read from the phone's own amplifier files by a separate reader, and is so
 * on the Pixel 10 Pro Fold too, where Linux has played through these chips (docs/pixel10-audio.md). Not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.cs35l43.h"
#include "hakios.lga_amp.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_spi.h"

#define AMP_BUS                 18
#define AMP_SPI_HZ              1000000u
#define RESET_BANK              LGA_GPIO_LSION
#define RESET_PAD               6
#define EVENT_BANK              LGA_GPIO_CPM    /* the chips' shared interrupt, open drain: low while one has something */
#define EVENT_PAD               41
#define RESET_MS                2               /* held low, and from high to the first message */
#define START_WAIT_MS           1500            /* after the bus's own start */

_Static_assert(AMP_SPI_HZ <= CS35L43_SPI_HZ_MAX, "faster than the chip takes with its PLL off");

static const struct side {
	const char *name;
	unsigned select;
	struct cs35l43_port port;
} sides[] = {
	{ "left", 0, { 6144000, 32, 16, 0 } },
	{ "right", 1, { 6144000, 32, 16, 1 } },
};
#define NSIDES (sizeof(sides) / sizeof(sides[0]))

static thread_call_t start_call;
static uint32_t mode;

static const char *
amp_xfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n)
{
	static const struct dw_ssi_mode spi = { AMP_SPI_HZ, false, false, false };
	return hakios_lga_spi_transfer_to(AMP_BUS, ((const struct side *)ctx)->select, &spi, tx, rx, n);
}

static void
amp_wait(void *ctx __unused, uint32_t us)
{
	delay_for_interval(us, NSEC_PER_USEC);
}

/* both chips in reset: their output stages off, whatever they were told */
static const char *
reset_low(void)
{
	return hakios_lga_gpio_drive(RESET_BANK, RESET_PAD, false);
}

/* the bus started, which also sees to the power of the subsystem the reset's pad is in, and both chips in reset for as long as
 * they need. That is read back at the pad: what was asked is not what is there if something else holds the wire */
static const char *
hold(void)
{
	struct lga_pad_state pad;
	const char *why = hakios_lga_spi_open(AMP_BUS);
	if (why == NULL) {
		why = hakios_lga_gpio_function(RESET_BANK, RESET_PAD, LGA_PAD_PLAIN);
	}
	if (why == NULL) {
		why = reset_low();
	}
	if (why == NULL) {
		why = hakios_lga_gpio_input(RESET_BANK, RESET_PAD);
	}
	if (why == NULL) {
		delay_for_interval(RESET_MS, NSEC_PER_MSEC);
		why = hakios_lga_gpio_read(RESET_BANK, RESET_PAD, &pad);
	}
	if (why == NULL && (!pad.driven || pad.out_level || pad.level)) {
		why = "the amplifiers' reset does not go low";
	}
	return why;
}

/* both chips through their reset and out of it */
static const char *
wake(void)
{
	const char *why = hold();
	if (why == NULL) {
		why = hakios_lga_gpio_drive(RESET_BANK, RESET_PAD, true);
	}
	if (why == NULL) {
		delay_for_interval(RESET_MS, NSEC_PER_MSEC);
	}
	return why;
}

static struct cs35l43
amp_of(const struct side *side)
{
	return (struct cs35l43){ amp_xfer, amp_wait, (void *)(uintptr_t)side };
}

static void
visit(const struct side *side)
{
	const struct cs35l43 amp = amp_of(side);
	struct cs35l43_state s;
	const char *why = cs35l43_look(&amp, &s);
	say("lga_amp: %s: ID %x, revision %x, on %x, blocks %x and %x, amplifier %x, gain %x, watchdog %x, events %x, %x, %x\n",
	    side->name, s.id, s.revision, s.global, s.blocks, s.blocks2, s.amp, s.gain, s.dc_watch, s.event1, s.event2, s.event3);
	if (why == NULL && mode >= 2) {
		why = cs35l43_setup(&amp, &side->port);
		if (why == NULL) {
			say("lga_amp: %s: set up, off and muted; gain %u dB, volume at most %d eighths of a dB\n", side->name,
			    CS35L43_GAIN_MAX_DB, CS35L43_VOLUME_MAX);
		}
	}
	if (why == NULL && mode >= 3) {
		why = cs35l43_ready(&amp);
		if (why == NULL) {
			why = cs35l43_open(&amp, CS35L43_MUTE);
		}
		if (why == NULL) {
			say("lga_amp: %s: on, muted: its port has a bit clock\n", side->name);
			why = cs35l43_stop(&amp);
		}
	}
	if (why != NULL) {
		say("lga_amp: %s: %s\n", side->name, why);
	}
}

/* ---- for whoever makes the port run (hakios.lga_amp.h) ---- */
static const char taken[] = "lga_amp= is on the command line: the amplifiers are its own";

const char *
hakios_lga_amps_hold(void)
{
	return mode != 0 ? taken : hold();
}

/* one step of turning on, for one side */
static const char *
one_step(const struct side *side, unsigned step, int eighths)
{
	const struct cs35l43 amp = amp_of(side);
	struct cs35l43_state s;

	switch (step) {
	case 0:
		return cs35l43_look(&amp, &s);
	case 1:
		return cs35l43_setup(&amp, &side->port);
	case 2:
		return cs35l43_ready(&amp);
	default:
		return cs35l43_open(&amp, eighths);
	}
}

const char *
hakios_lga_amps_on(int eighths)
{
	const char *why = mode != 0 ? taken : wake();

	/* each step is made on both before the next: neither output opens before both chips are known to be well */
	for (unsigned step = 0; why == NULL && step < 4; step++) {
		for (unsigned i = 0; why == NULL && i < NSIDES; i++) {
			why = one_step(&sides[i], step, eighths);
			if (why != NULL) {
				say("lga_amp: %s: %s\n", sides[i].name, why);
			}
		}
	}
	if (why != NULL && mode == 0) {
		hakios_lga_amps_off();
	}
	return why;
}

const char *
hakios_lga_amps_check(void)
{
	const char *why = NULL;

	for (unsigned i = 0; why == NULL && i < NSIDES; i++) {
		const struct cs35l43 amp = amp_of(&sides[i]);

		why = cs35l43_check(&amp);
		if (why == NULL) {
			why = cs35l43_held(&amp);
		}
		if (why != NULL) {
			say("lga_amp: %s: %s\n", sides[i].name, why);
		}
	}
	return why;
}

void
hakios_lga_amps_off(void)
{
	const char *why;

	for (unsigned i = 0; i < NSIDES; i++) {
		const struct cs35l43 amp = amp_of(&sides[i]);

		if ((why = cs35l43_stop(&amp)) != NULL) {
			say("lga_amp: %s: %s\n", sides[i].name, why);
		}
	}
	/* whatever the chips said: nothing plays with the reset low */
	if ((why = reset_low()) != NULL) {
		say("lga_amp: the reset: %s\n", why);
	}
}

static void
service(void *arg __unused, wait_result_t result __unused)
{
	struct lga_pad_state pad;
	const char *why = wake();
	if (why != NULL) {
		say("lga_amp: %s: nothing more\n", why);
	} else {
		for (unsigned i = 0; i < NSIDES; i++) {
			visit(&sides[i]);
		}
		if (hakios_lga_gpio_read(EVENT_BANK, EVENT_PAD, &pad) == NULL) {
			say("lga_amp: the chips' interrupt is %s\n", pad.level ? "high: nothing to say" : "low");
		}
		why = reset_low();
		say("lga_amp: %s\n", why == NULL ? "both in reset again" : why);
	}
	thread_terminate(current_thread());
}

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	thread_t thread;
	if (kernel_thread_start(service, NULL, &thread) != KERN_SUCCESS) {
		say("lga_amp: no thread to work in: nothing started\n");
		return;
	}
	thread_deallocate(thread);
}

__startup_func
static void
lga_amp_init(void)
{
	uint64_t deadline;
	if (!PE_parse_boot_argn("lga_amp", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("lga_amp: no call to start from: nothing started\n");
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_amp_init);
