/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/ui_cores_test.c: drivers/power/exynos/cpufreq/hakios.ui_cores.h on a computer, under the address and undefined-behaviour
 * sanitizers (tools/ui-cores-test.sh). Which cores the scheduler is offered while the interface is in use.
 *
 * What is checked:
 *   - mode 0 (and any unknown mode) gives the caller's mask back, whatever the inputs;
 *   - mode 2 never offers cpu0 and changes no other bit;
 *   - mode 1 drops cpu0 in the look that sees the interface in use, keeps it dropped for UICORES_LINGER_MS after the last
 *     such look and offers it again at that moment; before any use it offers cpu0;
 *   - mode 1 ignores the touch, the Power press and the display (the reference arm stays what it was);
 *   - mode 3 drops cpu0 only while frames move and a touch is less than UICORES_TOUCH_MS old (also one stamped after the
 *     look's clock); offers it for UICORES_PRESS_MS after a Power press, while the display is off, and after the display
 *     comes on until a new touch; the lock screen's own animation after a wake never takes it;
 *   - no mode ever gives back a mask without a core other than cpu0 unless the caller's had none;
 *   - a random walk of 200000 looks over every mode, touches, presses and display changes against a model of the rules.
 */
#include <stdint.h>
#include <stdio.h>

#include "../drivers/power/exynos/cpufreq/hakios.ui_cores.h"

static unsigned long checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint32_t seed = 4242;

static uint32_t
rnd(void)
{
	seed = seed * 1103515245u + 12345u;
	return seed >> 8;
}

static void
modes_fixed(void)
{
	static const uint32_t bases[] = { 0xf1, 0xff, 0x31, 0xf0, 0x1, 0x0, 0x11 };

	for (unsigned i = 0; i < sizeof(bases) / sizeof(bases[0]); i++) {
		for (int use = 0; use < 2; use++) {
			struct uicores_state s = { 0 };
			uint32_t b = bases[i];

			CHECK(uicores_mask(UICORES_OFFERED, b, use, 1000, &s) == b, "mode 0 base %#x use %d", b, use);
			CHECK(uicores_mask(9, b, use, 1000, &s) == b, "unknown mode base %#x use %d", b, use);
			uint32_t m = uicores_mask(UICORES_OFF_ALWAYS, b, use, 1000, &s);
			if ((b & ~UICORES_CPU0) != 0) {
				CHECK(m == (b & ~UICORES_CPU0), "mode 2 base %#x gave %#x", b, m);
			} else {
				CHECK(m == b, "mode 2 base %#x (no other core) gave %#x", b, m);
			}
		}
	}
}

static void
in_use_rule(void)
{
	struct uicores_state s = { 0 };
	uint64_t t = 50000;

	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0xf1, false, 10, &s) == 0xf1, "mode 1 before any use drops cpu0 (boot)");
	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0xf1, false, t, &s) == 0xf1, "mode 1 before any use drops cpu0");
	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0xf1, true, t, &s) == 0xf0, "mode 1 keeps cpu0 in the look in use");
	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0xf1, false, t + 1, &s) == 0xf0, "mode 1 gives cpu0 back at once");
	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0xf1, false, t + UICORES_LINGER_MS - 1, &s) == 0xf0,
	    "mode 1 gives cpu0 back before the linger");
	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0xf1, false, t + UICORES_LINGER_MS, &s) == 0xf1,
	    "mode 1 does not give cpu0 back at the linger's end");
	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0x1, true, t + 2000, &s) == 0x1, "mode 1 left the scheduler nothing");
	CHECK(UICORES_LINGER_MS >= 100 && UICORES_LINGER_MS <= 2000, "linger %u ms out of a sane range", UICORES_LINGER_MS);
}

static void
mode1_ignores_the_rest(void)
{
	struct uicores_state s = { 0 };
	uint64_t t = 90000;

	s.seen_press = true;
	s.press_ms = t;
	s.display_off = true;
	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0xf1, true, t, &s) == 0xf0, "mode 1 followed the press or the display");
	s.display_off = false;
	CHECK(uicores_mask(UICORES_OFF_IN_USE, 0xf1, true, t + 1, &s) == 0xf0, "mode 1 followed the display coming on");
	CHECK(uicores_mask(UICORES_OFF_DRIVEN, 0xf1, true, t + 2, &s) == 0xf1, "mode 3 dropped cpu0 with no touch at all");
}

/* the phone's day: a scroll, a fling's coast, a lock, the lock screen after the wake, a swipe up */
static void
driven_rule(void)
{
	struct uicores_state s = { 0 };
	uint64_t t = 200000;
	const uint32_t D = UICORES_OFF_DRIVEN;

	CHECK(uicores_mask(D, 0xf1, true, t, &s) == 0xf1, "mode 3: frames with no touch ever dropped cpu0");
	s.seen_touch = true;
	s.touch_ms = t + 1000;
	CHECK(uicores_mask(D, 0xf1, false, t + 1000, &s) == 0xf1, "mode 3: a touch with no frames dropped cpu0");
	s.touch_ms = t + 10;
	CHECK(uicores_mask(D, 0xf1, true, t + 20, &s) == 0xf0, "mode 3: a scroll kept cpu0");
	CHECK(uicores_mask(D, 0xf1, true, t + 5, &s) == 0xf0, "mode 3: a touch stamped after the look kept cpu0");
	CHECK(uicores_mask(D, 0xf1, true, t + 10 + UICORES_TOUCH_MS - 1, &s) == 0xf0, "mode 3: the coast kept cpu0");
	CHECK(uicores_mask(D, 0xf1, true, t + 10 + UICORES_TOUCH_MS, &s) == 0xf1,
	    "mode 3: frames long after the touch still drop cpu0");
	s.touch_ms = t + 3000;
	CHECK(uicores_mask(D, 0xf1, true, t + 3000, &s) == 0xf0, "mode 3: a new touch kept cpu0");
	CHECK(uicores_mask(D, 0xf1, false, t + 3000 + UICORES_LINGER_MS - 1, &s) == 0xf0, "mode 3: no linger after frames");
	CHECK(uicores_mask(D, 0xf1, false, t + 3000 + UICORES_LINGER_MS, &s) == 0xf1, "mode 3: the frame linger never ends");

	/* the lock: a Power press while the finger's frames still run */
	s.touch_ms = t + 4000;
	CHECK(uicores_mask(D, 0xf1, true, t + 4000, &s) == 0xf0, "mode 3: touched again, cpu0 not dropped");
	s.seen_press = true;
	s.press_ms = t + 4100;
	CHECK(uicores_mask(D, 0xf1, true, t + 4100, &s) == 0xf1, "mode 3 dropped cpu0 at the press");
	CHECK(uicores_mask(D, 0xf1, true, t + 4099, &s) == 0xf1, "mode 3 dropped cpu0 with the press stamped after the look");
	CHECK(uicores_mask(D, 0xf1, true, t + 4100 + UICORES_PRESS_MS - 1, &s) == 0xf1,
	    "mode 3 dropped cpu0 before the press window's end");
	s.display_off = true;
	CHECK(uicores_mask(D, 0xf1, true, t + 9000, &s) == 0xf1, "mode 3 dropped cpu0 with the display off");

	/* the wake: a press, the display on, the lock screen animating, no finger */
	s.press_ms = t + 20000;
	CHECK(uicores_mask(D, 0xf1, true, t + 20000, &s) == 0xf1, "mode 3 dropped cpu0 at the wake press");
	s.display_off = false;
	for (uint64_t at = t + 20050; at < t + 32000; at += 40) {
		CHECK(uicores_mask(D, 0xf1, true, at, &s) == 0xf1, "mode 3: the lock screen after the wake dropped cpu0 at %llu",
		    (unsigned long long)(at - t));
	}
	/* a touch from just before the display came on does not count */
	s.touch_ms = s.on_ms - 1;
	CHECK(uicores_mask(D, 0xf1, true, t + 32010, &s) == 0xf1, "mode 3 counted a touch from before the wake");
	/* the swipe up after it does */
	s.touch_ms = t + 32040;
	CHECK(uicores_mask(D, 0xf1, true, t + 32040, &s) == 0xf0, "mode 3: the swipe after the wake kept cpu0");
	CHECK(uicores_mask(D, 0x1, true, t + 32041, &s) == 0x1, "mode 3 changed a cpu0-only mask");
	CHECK(UICORES_TOUCH_MS >= 1000 && UICORES_TOUCH_MS <= 4000, "touch window %u ms out of a sane range", UICORES_TOUCH_MS);
	CHECK(UICORES_PRESS_MS >= 1000 && UICORES_PRESS_MS <= 5000, "press window %u ms out of a sane range", UICORES_PRESS_MS);
	CHECK(UICORES_PRESS_MS > UICORES_LINGER_MS, "the press window is no longer than the linger");
}

static void
random_walk(void)
{
	struct uicores_state s = { 0 };
	uint64_t now = 0, last = 0, on = 0;
	int seen = 0, seen_on = 0, was_off = 0;

	for (int i = 0; i < 200000; i++) {
		uint32_t mode = rnd() % 5, base = (rnd() & 0xff) | ((rnd() & 1) ? 0xf0 : 0);
		int use = (rnd() % 5) == 0;

		now += 1 + rnd() % 120;
		if (rnd() % 8 == 0) {
			s.seen_touch = true;
			s.touch_ms = now + rnd() % 3;   /* now, or stamped just after the look */
		}
		if (rnd() % 40 == 0) {
			s.seen_press = true;
			s.press_ms = now + rnd() % 3;
		}
		if (rnd() % 60 == 0) {
			s.display_off = !s.display_off;
		}
		if (use) {
			last = now;
			seen = 1;
		}
		if (was_off && !s.display_off) {
			on = now;
			seen_on = 1;
		}
		was_off = s.display_off;
		int moving = seen && now - last < UICORES_LINGER_MS;
		int busy = s.display_off || (s.seen_press && (now < s.press_ms || now - s.press_ms < UICORES_PRESS_MS));
		int driven = s.seen_touch && (now < s.touch_ms || now - s.touch_ms < UICORES_TOUCH_MS) &&
		    (!seen_on || s.touch_ms >= on);
		uint32_t m = uicores_mask(mode, base, use, now, &s);
		int drop = (base & ~UICORES_CPU0) != 0 && (mode == UICORES_OFF_ALWAYS ||
		    (mode == UICORES_OFF_IN_USE && moving) || (mode == UICORES_OFF_DRIVEN && moving && driven && !busy));
		CHECK(m == (drop ? base & ~UICORES_CPU0 : base), "walk %d mode %u base %#x use %d gave %#x", i, mode, base, use, m);
		CHECK((m & ~base) == 0, "walk %d added a core: base %#x gave %#x", i, base, m);
		CHECK(m != 0 || base == 0, "walk %d left nothing from %#x", i, base);
	}
}

int
main(void)
{
	modes_fixed();
	in_use_rule();
	mode1_ignores_the_rest();
	driven_rule();
	random_walk();
	printf("ui-cores: %lu checks, %lu failures\n", checks, failures);
	return failures != 0;
}
