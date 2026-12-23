/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's sleep, its first step: a rehearsal. The kernel stays awake; this reads what a sleep would need to know and says it in the
 * log. When a sleep may begin and what ends it is plain C beside this file (hakios.s2idle.h, hakios.lga_wake.h).
 *
 *   lga_suspend=0   off (the default), as any number not here: nothing read
 *   lga_suspend=1   once iOS has had a minute to start: which parts of the SoC have power, for each keeps a sleeping phone from
 *                   using little; then ten rehearsed sleeps of at most a minute, each with the line that would have woken the
 *                   phone and after how long, or what would not have let it sleep
 * It needs lga_gpio=1 for the lines, and lga_cpm=3 for the subsystems' power; without either it says so. No register is written
 * and no power is switched, but asking for the subsystems' power sends the CPM nine questions, once.
 *
 * There is no step that sleeps: that is a wait of the boot core inside XNU's own way to sleep, which the fork still has switched off
 * for this phone. docs/pixel10-sleep.md says what is missing, in order.
 *
 * Sources: hakios.lga_wake.h, hakios.cpm_msg.h. Not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.cpm_msg.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_wake.h"

#define START_WAIT_MS   60000
#define SLEEP_MS        60000
#define BETWEEN_MS      5000
#define REHEARSALS      10

static const struct {
	const char *name;
	uint8_t id;
} subsystems[] = {
	{ "the always-on core", CPM_SS_AOC },
	{ "the video codec", CPM_SS_CODEC_3P },
	{ "the display", CPM_SS_DPU },
	{ "the GPU", CPM_SS_GPU },
	{ "the modem's PCIe", CPM_SS_HSIO_N },
	{ "Wi-Fi's PCIe and the storage", CPM_SS_HSIO_S },
	{ "the slow buses, east", CPM_SS_LSIO_E },
	{ "the slow buses, north", CPM_SS_LSIO_N },
	{ "the slow buses, south", CPM_SS_LSIO_S },
};

static thread_call_t start_call;

static uint64_t
now_ms(void)
{
	uint64_t ns;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_MSEC;
}

static const char *
read_lines(bool *answered, uint32_t *levels)
{
	struct lga_pad_state pad[LGA_WAKES];

	for (unsigned i = 0; i < LGA_WAKES; i++) {
		const char *why = hakios_lga_gpio_read(LGA_GPIO_CPM, lga_wake_pad[i], &pad[i]);
		if (why != NULL) {
			return why;
		}
	}
	*answered = lga_wake_levels(pad, levels);
	return NULL;
}

static void
say_power(void)
{
	for (unsigned i = 0; i < sizeof(subsystems) / sizeof(subsystems[0]); i++) {
		uint32_t state;
		const char *why = hakios_lga_cpm_power_get(subsystems[i].id, &state);
		if (why != NULL) {
			say("lga_suspend: %s: %s\n", subsystems[i].name, why);
			return;
		}
		say("lga_suspend: %s: power state %u\n", subsystems[i].name, state);
	}
}

/* one rehearsed sleep; not NULL: the lines cannot be read */
static const char *
rehearse(unsigned nth)
{
	struct s2idle s;
	bool answered;
	uint32_t levels, looks = 0;
	uint64_t began = now_ms();
	enum s2idle_end end;
	const char *why = read_lines(&answered, &levels);

	if (why != NULL) {
		return why;
	}
	if (!answered) {
		return "the pin controller does not answer";
	}
	if (!s2idle_begin(&s, lga_wake_line, LGA_WAKES, levels, began, SLEEP_MS)) {
		say("lga_suspend: rehearsal %u: would not have slept: %s (lines %x)\n", nth,
		    s2idle_refuse(lga_wake_line, LGA_WAKES, levels), levels);
		return NULL;
	}
	do {
		delay_for_interval(s2idle_wait_ms(&s, now_ms()), NSEC_PER_MSEC);
		why = read_lines(&answered, &levels);
		if (why != NULL) {
			return why;
		}
		looks++;
		end = s2idle_look(&s, answered, levels, now_ms());
	} while (end == S2IDLE_SLEEPS);
	say("lga_suspend: rehearsal %u: woken by %s after %llu ms, %u looks, %u without an answer (lines %x, waking %x)\n", nth,
	    end == S2IDLE_LINE ? lga_wake_line[s.by].name : "the clock", now_ms() - began, looks, s.silent, levels, s.armed);
	return NULL;
}

static void
run(void *arg __unused, wait_result_t result __unused)
{
	const char *why = NULL;

	say_power();
	for (unsigned i = 1; i <= REHEARSALS && why == NULL; i++) {
		why = rehearse(i);
		delay_for_interval(BETWEEN_MS, NSEC_PER_MSEC);
	}
	say("lga_suspend: %s\n", why != NULL ? why : "the rehearsals are over; the phone never slept");
	thread_terminate(current_thread());
}

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	thread_t thread;
	if (kernel_thread_start(run, NULL, &thread) != KERN_SUCCESS) {
		say("lga_suspend: no thread to rehearse on\n");
		return;
	}
	thread_deallocate(thread);
}

__startup_func
static void
lga_suspend_init(void)
{
	uint32_t mode = 0;
	uint64_t deadline;

	if (!PE_parse_boot_argn("lga_suspend", &mode, sizeof(mode)) || mode != 1) {
		return;
	}
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("lga_suspend: no call to start from\n");
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_suspend_init);
