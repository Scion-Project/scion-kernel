/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's power and volume keys for iOS. What the keys are wired to and when a reading is believed is plain C
 * beside this file (hakios.lga_keys.h, and hakios.key_state.h, shared with the Galaxy S9's keys); how a key reaches iOS
 * is hakios.key_post.h. This file reads the pads and keeps the time.
 *
 *   lga_keys=0   off, as any number not here: no pad read
 *   lga_keys=1   watched and said in the log; iOS is told nothing
 *   lga_keys=2   ... and iOS is told (the default)
 * It needs lga_gpio=1, which lets pads be read; without it this says so once and stops. Told to iOS by default, because
 * the worst a wrong reading can do is bounded: no key is believed before it was seen released, and none stays held for
 * more than 20 s (hakios.lga_keys.h). Nothing here writes a register: not the pads', not the PMIC's.
 *
 * Looked at from a thread, not by interrupt. Each pad has an interrupt of its own, but taking it means writing the pad's
 * enable and acknowledge registers, and this only reads. The cost: 33 wake-ups a second of one core, three pads read at
 * each (nine registers), whether the screen is on or not; 125 a second for the one or two looks that confirm a change.
 * A press is told to iOS within 40 ms, and one shorter than 30 ms can be missed.
 *
 * The press that wakes the screen is a press like any other here: this kernel does not suspend on the Pixel 10, so the
 * thread sees it. Once the phone does suspend, a press that woke it can be over before the first look, as it was on the
 * Galaxy S9 (issue 825): a suspend for this phone has to tell this driver which key woke it.
 *
 * Holding the power key until the phone restarts is the PMIC's own doing. It asks nothing of the kernel, works when the
 * kernel is hung, and nothing here changes it.
 *
 * Sources: hakios.lga_keys.h. Not run on a phone.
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
#include <sys/hakios.input.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.key_post.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_keys.h"

#define START_WAIT_MS   1500            /* after the pads' own start (hakios.lga_gpio.c), and out of the way of the boot's log */
#define MINUTE_MS       60000

enum { MODE_OFF, MODE_LOG, MODE_IOS, MODES };

static const uint32_t buttons[LGA_KEYS] = {
	[LGA_KEY_POWER] = HAKIOS_BUTTON_LOCK,
	[LGA_KEY_VOLUME_DOWN] = HAKIOS_BUTTON_VOLUME_DOWN,
	[LGA_KEY_VOLUME_UP] = HAKIOS_BUTTON_VOLUME_UP,
};

static uint32_t mode;
static thread_call_t start_call;
static struct lga_keys keys;            /* the thread's own, with what is below */
static bool told[LGA_KEYS];             /* held, as iOS was last told */

static uint64_t
now_ms(void)
{
	uint64_t ns;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_MSEC;
}

static const char *
read_pads(struct lga_pad_state s[LGA_KEYS])
{
	for (unsigned i = 0; i < LGA_KEYS; i++) {
		const char *why = hakios_lga_gpio_read(LGA_GPIO_CPM, lga_key_wiring[i].pad, &s[i]);
		if (why != NULL) {
			return why;
		}
	}
	return NULL;
}

/* iOS told of a key only when that differs from what it was told last: every down gets its up, whatever ended it */
static void
tell(unsigned i)
{
	if (told[i] != keys.key[i].held) {
		told[i] = keys.key[i].held;
		if (mode == MODE_IOS) {
			hakios_key_post(buttons[i], told[i]);
		}
	}
}

static void
say_seen(unsigned i, enum lga_key_saw saw, const struct lga_pad_state *s)
{
	const char *name = lga_key_wiring[i].name;
	switch (saw) {
	case LGA_KEY_NOTHING:
		break;
	case LGA_KEY_RELEASED:
		say("lga_keys: %s seen released: believed from here on\n", name);
		break;
	case LGA_KEY_DOWN:
		say("lga_keys: %s down%s\n", name, mode == MODE_IOS ? "" : " (iOS not told)");
		break;
	case LGA_KEY_UP:
		say("lga_keys: %s up\n", name);
		break;
	case LGA_KEY_PAD_CHANGED:
		say("lga_keys: %s: its pad is no longer as it was found (function %x, pull %u, %s): not believed until it is\n", name,
		    s->function, s->pull, s->driven ? "driven" : "not driven");
		break;
	case LGA_KEY_TOO_LONG:
		say("lga_keys: %s held for %u s: let go for iOS, not believed until it is seen released\n", name, LGA_KEYS_HELD_MS / 1000);
		break;
	case LGA_KEY_TOO_OFTEN:
		say("lga_keys: %s changed more than %u times within a second: no key does that, left alone from here on\n", name,
		    LGA_KEYS_CHANGES);
		break;
	}
}

static void
say_minute(void)
{
	static uint32_t before;
	uint32_t p = keys.key[LGA_KEY_POWER].presses, d = keys.key[LGA_KEY_VOLUME_DOWN].presses,
	    u = keys.key[LGA_KEY_VOLUME_UP].presses;
	if (p + d + u != before) {
		say("lga_keys: presses so far: power %u, volume down %u, volume up %u\n", p, d, u);
		before = p + d + u;
	}
}

static void
watch(void *arg __unused, wait_result_t result __unused)
{
	struct lga_pad_state s[LGA_KEYS];
	enum lga_key_saw saw[LGA_KEYS];
	uint64_t minute = now_ms() + MINUTE_MS;
	const char *why = read_pads(s);

	if (why != NULL) {
		say("lga_keys: no power or volume keys: %s (they need lga_gpio=1)\n", why);
		thread_terminate(current_thread());
		return;
	}
	for (unsigned i = 0; i < LGA_KEYS; i++) {
		say("lga_keys: %s: cpm pad %x, function %x, pull %u%s%s, reads %s\n", lga_key_wiring[i].name, lga_key_wiring[i].pad,
		    s[i].function, s[i].pull, s[i].driven ? ", DRIVEN: left alone" : "",
		    lga_key_as_stock((enum lga_key_id)i, &s[i]) ? "" : " (not as the stock kernel sets it)",
		    s[i].level ? "released" : "held: believed once it is seen released");
	}
	if (!lga_keys_begin(&keys, s, now_ms())) {
		say("lga_keys: the pin controller does not answer (all zeros or all ones): no power or volume keys\n");
		thread_terminate(current_thread());
		return;
	}
	say("lga_keys: watching every %u ms, %s\n", LGA_KEYS_IDLE_MS, mode == MODE_IOS ? "for iOS" : "for the log alone");
	while (lga_keys_any(&keys)) {
		delay_for_interval(lga_keys_wait_ms(&keys), NSEC_PER_MSEC);
		why = read_pads(s);
		if (why != NULL) {
			break;
		}
		lga_keys_look(&keys, s, now_ms(), saw);
		for (unsigned i = 0; i < LGA_KEYS; i++) {
			tell(i);
			say_seen(i, saw[i], &s[i]);
		}
		if (now_ms() >= minute) {
			say_minute();
			minute = now_ms() + MINUTE_MS;
		}
	}
	for (unsigned i = 0; i < LGA_KEYS; i++) {
		lga_key_doubt(&keys.key[i]);
		tell(i);
	}
	say("lga_keys: no longer watching: %s\n", why != NULL ? why : "no key left");
	thread_terminate(current_thread());
}

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	thread_t thread;
	if (kernel_thread_start(watch, NULL, &thread) != KERN_SUCCESS) {
		say("lga_keys: no thread to watch from: no power or volume keys\n");
		return;
	}
	thread_deallocate(thread);
}

__startup_func
static void
lga_keys_init(void)
{
	uint64_t deadline;
	if (!PE_parse_boot_argn("lga_keys", &mode, sizeof(mode))) {
		mode = MODE_IOS;
	}
	if (mode == MODE_OFF || mode >= MODES) {
		return;
	}
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("lga_keys: no call to start from: no power or volume keys\n");
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_keys_init);
