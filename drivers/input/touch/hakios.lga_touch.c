/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's touch screen: FocalTech's FT3683U on SPI bus 20, polled. Its fingers reach iOS the way the other phones'
 * do in the same tree (hakios.touch_post.h). The chip is plain C beside this file: hakios.ft3683u.h reads it (and has
 * no way to write to it), hakios.ft3683u_touch.h turns its reports into fingers; both run on a computer against a model
 * (tools/ft3683u-test.sh). This file is where the chip is on this phone and what is done with it. Needs lga_cpm=3,
 * lga_gpio=2 and lga_spi=3 on the command line.
 *
 *   lga_touch=1   a look: its two supplies and its reset as the PMIC has them, then its ID, firmware and mode
 *   lga_touch=2   ... then read every POLL_MS; what the fingers do goes to the log only
 *   lga_touch=3   ... and to iOS
 * Nothing is touched without lga_touch=. lga_touch_trace=N says the first N changes (100 with 2, none with 3).
 *
 * What it does not do, and why (docs/pixel10-touch.md has the whole of it):
 *   - it switches no supply and drives no reset. Both are the PMIC's (LDO26S 3.3 V, LDO27S 1.8 V, pad 17 low is reset), so
 *     either would be a PMIC write. If the PMIC says one of them is off, or the reset is held, it stops before the bus is
 *     opened: the pads of a chip without power must not be driven
 *   - it takes no interrupt. The chip's is a pad of the always-on core's controller (aoc 65), and how long and which way
 *     it pulses is a setting of the chip's firmware that is not known. The report is read whether or not there is news
 *   - it never gives the bus away. The always-on core (AoC) could read the chip while the screen is off; nothing here
 *     wants that. When its firmware runs (lga_aoc=5) it is asked for the bus (hakios.lga_touch_bus.h). Whatever it answers,
 *     the pads decide: the function a pad is on lets one side drive it and not the other. While the data pad is not on SPI
 *     every finger is lifted and nothing is sent; the pads are put back on SPI only after the AoC has given the bus
 *
 * Sources: the phone's stock device tree, Google's factory image CP3A.261005.005 ("focaltech,ts" on the bus of
 * 0x0db33000, its supplies, reset and interrupt, the panel's 1080 by 2424); who has the bus is read from Google's
 * GPL-2.0 touch bus negotiator, for the facts. Not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/sysctl.h>
#include "hakios.cpm_msg.h"
#if __has_include("hakios.dark.h")       /* the iOS 16.5 tree's; the iOS 27 tree has no such question for this phone */
#include "hakios.dark.h"
#define SCREEN_DARK()   hakios_dark_saving()
#else
#define SCREEN_DARK()   false
#endif
#include "hakios.ft3683u.h"
#include "hakios.ft3683u_touch.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_spi.h"
#include "hakios.lga_touch_bus.h"
#include "hakios.poll_thread.h"
#include "hakios.touch_post.h"

#define TOUCH_BUS               20
#define TOUCH_SPI_HZ            5000000u        /* stock: 20 MHz, with a sample delay the bus's driver does not set */
#define SUPPLY_ANALOG           CPM_PMIC_LDO_S(26)
#define SUPPLY_IO               CPM_PMIC_LDO_S(27)
#define PMIC_RESET_PAD          17
#define DATA_IN_PAD             73              /* aoc */
#define DATA_IN_FUNCTION        5
#define EVENT_PAD               65              /* aoc, only looked at */
#define START_WAIT_MS           1500            /* after the bus's own start */
#define IDENTIFY_TRIES          10
#define IDENTIFY_GAP_MS         200
#define POLL_MS                 4
#define DARK_POLL_MS            32              /* the screen dark and no finger down (touch_dark_poll=) */
#define LOST_POLL_MS            500             /* the chip no longer answers */
#define LOST_AFTER              25              /* failed reads in a row */
#define OWNER_EVERY             256             /* reads between two looks at whose the bus is */
#define BROKEN_SAID             3               /* reports that make no sense, written out */
#define SUMMARY_MS              60000
#define TOUCH_PRIORITY          92              /* as the S9's: at the default a finger's moves came in bursts under load */

static thread_call_t start_call;
static uint32_t mode;
static uint32_t trace_left;
static uint32_t dark_poll_ms = DARK_POLL_MS;
static struct ft3683u_fingers fingers = { .panel = { 1080, 2424 } };
static struct {
	uint32_t reads, failed, failed_in_a_row, changes, event_low;
	bool lost;
	bool away;                              /* the bus is not the main CPU's */
} seen;

/* the same name as the S9's (hakios.s6sy761.c): the first-boot report reads it. A kernel has one of the two drivers */
static uint32_t touch_events;
SYSCTL_DECL(_kern_hakios);
SYSCTL_UINT(_kern_hakios, OID_AUTO, touch_events, CTLFLAG_RD | CTLFLAG_LOCKED, &touch_events, 0,
    "finger events read from the FT3683U");

/* a kernel built without the always-on core's driver (CONFIG_HAKIOS_LGA_TOUCH_BUS): nobody runs there, nobody to ask */
__attribute__((weak)) const char *
hakios_lga_touch_bus_open(void)
{
	return "this kernel has no driver for the always-on core";
}

__attribute__((weak)) bool
hakios_lga_touch_bus_unsettled(void)
{
	return false;
}

__attribute__((weak)) const char *
hakios_lga_touch_bus_ask(void)
{
	return "there is no always-on core to ask for the bus";
}

static const char *
touch_xfer(void *ctx __unused, const uint8_t *tx, uint8_t *rx, size_t n)
{
	static const struct dw_ssi_mode spi = { TOUCH_SPI_HZ, false, false, false };
	return hakios_lga_spi_transfer(TOUCH_BUS, &spi, tx, rx, n);
}

static void
touch_wait(void *ctx __unused, uint32_t us)
{
	delay_for_interval(us, NSEC_PER_USEC);
}

static const struct ft3683u chip = { touch_xfer, touch_wait, NULL };

static uint64_t
now_ms(void)
{
	uint64_t ns;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_MSEC;
}

/* ---- before the bus is opened ---- */

/* false only if the PMIC says it is off; a PMIC that cannot be asked is said and does not stop anything */
static bool
supply_ok(const char *name, uint16_t rail)
{
	bool on = false;
	const char *why = hakios_lga_cpm_rail_is_on(rail, &on);
	if (why != NULL) {
		say("lga_touch: is %s on? %s\n", name, why);
		return true;
	}
	say("lga_touch: %s is %s\n", name, on ? "on" : "off");
	return on;
}

static const char *
powered(void)
{
	struct cpm_pmic_pad reset;
	uint32_t aoc = 0;
	const char *why = hakios_lga_cpm_power_get(CPM_SS_AOC, &aoc);
	if (why != NULL) {
		return why;             /* no CPM, no bus either */
	}
	say("lga_touch: the always-on core's subsystem is in state %u\n", aoc);
	/* the event line is a pad of that core: reading a register of a part without power restarts the phone. Two of
	 * Google's files name two values for "on", 2 and 3 (hakios.cpm_ops.h) */
	if (aoc != 2 && aoc != 3) {
		return "the always-on core's part of the chip has no power: its pads not touched";
	}
	bool analog = supply_ok("LDO26S (3.3 V)", SUPPLY_ANALOG), io = supply_ok("LDO27S (1.8 V)", SUPPLY_IO);
	if (!analog || !io) {
		return "the chip has no power, and switching a supply on is a PMIC write this kernel does not make";
	}
	why = hakios_lga_cpm_pmic_pad(PMIC_RESET_PAD, &reset);
	if (why != NULL) {
		say("lga_touch: is it held in reset? %s\n", why);
		return NULL;
	}
	say("lga_touch: its reset, the PMIC's pad %u, is %s, %s\n", PMIC_RESET_PAD, reset.output ? "driven" : "an input",
	    reset.high ? "high" : "low");
	return reset.output && !reset.high ? "the chip is held in reset, and letting it go is a PMIC write this kernel does not make" :
	    NULL;
}

static const char *
identify(void)
{
	struct ft3683u_info info;
	const char *why = NULL;
	for (unsigned try = 0; try < IDENTIFY_TRIES; try++) {
		why = ft3683u_identify(&chip, &info);
		if (why == NULL) {
			break;
		}
		delay_for_interval(IDENTIFY_GAP_MS, NSEC_PER_MSEC);
	}
	say("lga_touch: ID %02x%02x, firmware %02x.%02x, vendor %02x, work mode %02x, power mode %02x\n", info.id_high, info.id_low,
	    info.fw_major, info.fw_minor, info.vendor, info.work_mode, info.power_mode);
	return why;
}

/* ---- the fingers ---- */

static void
tell(const struct ft3683u_change *c, unsigned n)
{
	static const struct { const char *name; uint32_t type; } what[] = {
		[FT3683U_DOWN] = { "down", HAKIOS_TOUCH_DOWN }, [FT3683U_MOVE] = { "moved", HAKIOS_TOUCH_MOVE },
		[FT3683U_UP] = { "up", HAKIOS_TOUCH_UP },
	};
	for (unsigned i = 0; i < n; i++) {
		const struct hakios_touch_place at = { c[i].x, c[i].y, ft3683u_pixel(c[i].x, fingers.panel.width),
			ft3683u_pixel(c[i].y, fingers.panel.height) };
		if (trace_left > 0) {
			trace_left--;
			say("lga_touch: t %llu ms: finger %u %s at %u,%u\n", (unsigned long long)now_ms(), c[i].finger,
			    what[c[i].type].name, at.pixel_x, at.pixel_y);
		}
		if (mode >= 3) {
			hakios_touch_post_finger(what[c[i].type].type, c[i].finger, &at);
		}
	}
	seen.changes += n;
	touch_events += n;
}

/* no finger is left down for good when the reports stop coming */
static void
lift_all(void)
{
	struct ft3683u_change c[FT3683U_CHANGES_MAX];
	tell(c, ft3683u_lift(&fingers, 0, c));
}

static bool
bus_is_ours(void)
{
	struct lga_pad_state pad;
	return hakios_lga_gpio_read(LGA_GPIO_AOC, DATA_IN_PAD, &pad) == NULL &&
	       lga_pad_function_of(pad.function) == DATA_IN_FUNCTION;
}

static void
read_once(uint32_t ms)
{
	uint8_t report[FT3683U_REPORT_BYTES];
	struct ft3683u_change c[FT3683U_CHANGES_MAX];
	const char *why = ft3683u_read(&chip, FT3683U_REG_REPORT, report, sizeof(report));
	seen.reads++;
	if (why == NULL) {
		if (seen.lost) {
			say("lga_touch: the chip answers again\n");
		}
		seen.lost = false;
		seen.failed_in_a_row = 0;
		uint32_t broken = fingers.broken;
		tell(c, ft3683u_take(&fingers, report, ms, c));
		if (fingers.broken != broken && broken < BROKEN_SAID) {
			say("lga_touch: a report that makes no sense: %02x %02x %02x %02x  %02x %02x %02x %02x %02x %02x %02x %02x\n",
			    report[0], report[1], report[2], report[3], report[4], report[5], report[6], report[7], report[8],
			    report[9], report[10], report[11]);
		}
		return;
	}
	seen.failed++;
	if (++seen.failed_in_a_row == LOST_AFTER) {
		say("lga_touch: %u reads failed in a row (%s): every finger lifted, asked every %u ms from now on\n", LOST_AFTER, why,
		    LOST_POLL_MS);
		seen.lost = true;
		lift_all();
	}
}

/* lga_touch=2: does the interrupt's level say anything a poll does not? Only while the pad is the main CPU's to read */
static void
look_at_event_pad(void)
{
	struct lga_pad_state pad;
	if (mode == 2 && hakios_lga_gpio_read(LGA_GPIO_AOC, EVENT_PAD, &pad) == NULL && !pad.level) {
		seen.event_low++;
	}
}

static void
summary(void)
{
	say("lga_touch: a minute: %u reads, %u failed, %u changes; reports: %u broken, %u seen twice, %u empty with a finger down, "
	    "%u fingers timed out; interrupt low %u times\n", seen.reads, seen.failed, seen.changes, fingers.broken, fingers.repeated,
	    fingers.empty_while_down, fingers.timed_out, seen.event_low);
}

static uint32_t
pause_ms(void)
{
	if (seen.lost) {
		return LOST_POLL_MS;
	}
	return dark_poll_ms > POLL_MS && !ft3683u_any_down(&fingers) && SCREEN_DARK() ? dark_poll_ms : POLL_MS;
}

/* the always-on core asked for the bus; its pads put back on SPI if it had them. The end of it is what the pads say */
static void
get_bus(void)
{
	const char *why = hakios_lga_touch_bus_ask();
	if (why == NULL && !bus_is_ours()) {
		why = hakios_lga_spi_pads_back(TOUCH_BUS);
	}
	bool away = !bus_is_ours();
	if (!away) {
		say("lga_touch: the bus is the main CPU's%s%s\n", why != NULL ? " by its pads, though " : "", why != NULL ? why : "");
	} else if (!seen.away) {
		say("lga_touch: the data pad is not on SPI: every finger lifted, nothing read, the bus asked for every %u ms: %s\n",
		    LOST_POLL_MS, why != NULL ? why : "it did not go back to SPI");
	}
	seen.away = away;
}

/* true: the bus may be used now */
static bool
have_bus(void)
{
	bool look = seen.away || seen.reads % OWNER_EVERY == 0 || seen.failed_in_a_row > 0;
	bool unsettled = hakios_lga_touch_bus_unsettled();
	if (unsettled || (look && !bus_is_ours())) {
		lift_all();
		get_bus();
	} else if (look) {
		seen.away = false;
	}
	return !seen.away;
}

static void
watch(void)
{
	uint64_t last = now_ms(), said = last;
	for (;;) {
		if (!have_bus()) {
			delay_for_interval(LOST_POLL_MS, NSEC_PER_MSEC);
			continue;
		}
		uint64_t now = now_ms();
		look_at_event_pad();
		read_once((uint32_t)(now - last));
		last = now;
		if (now - said >= SUMMARY_MS) {
			said = now;
			if (seen.changes > 0 || seen.failed > 0 || fingers.broken > 0) {
				summary();
			}
		}
		delay_for_interval(pause_ms(), NSEC_PER_MSEC);
	}
}

static void
service(void *arg __unused, wait_result_t result __unused)
{
	struct lga_pad_state pad;
	const char *why = powered();
	if (why == NULL) {
		why = hakios_lga_spi_open(TOUCH_BUS);
	}
	if (why == NULL) {
		why = identify();
	}
	if (why == NULL && hakios_lga_gpio_read(LGA_GPIO_AOC, EVENT_PAD, &pad) == NULL) {
		say("lga_touch: its interrupt's pad: function %u, %s\n", lga_pad_function_of(pad.function), pad.level ? "high" : "low");
	}
	if (why == NULL && mode >= 2) {
		say("lga_touch: read every %u ms, the fingers go to %s\n", POLL_MS, mode >= 3 ? "iOS" : "the log only");
		const char *alone = hakios_lga_touch_bus_open();
		if (alone != NULL) {
			say("lga_touch: the bus is not shared: %s\n", alone);
		}
		watch();
	}
	if (why != NULL) {
		say("lga_touch: %s\n", why);
	}
	thread_terminate(current_thread());
}

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	thread_t thread;
	if (kernel_thread_start_priority(service, NULL, TOUCH_PRIORITY, &thread) != KERN_SUCCESS) {
		say("lga_touch: no thread to work in: nothing started\n");
		return;
	}
	thread_deallocate(thread);
}

__startup_func
static void
lga_touch_init(void)
{
	uint64_t deadline;
	if (!PE_parse_boot_argn("lga_touch", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	trace_left = mode == 2 ? 100 : 0;
	PE_parse_boot_argn("lga_touch_trace", &trace_left, sizeof(trace_left));
	PE_parse_boot_argn("touch_dark_poll", &dark_poll_ms, sizeof(dark_poll_ms));
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("lga_touch: no call to start from: nothing started\n");
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_touch_init);
