/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/screen_off_test.c: drivers/power/exynos/suspend/hakios.screen_off.h on a computer, under the address and undefined-behaviour
 * sanitizers (tools/screen-off-test.sh). What the Galaxy S9's kernel changes while the screen is off (docs/ios27/SLEEP.md).
 *
 * What is checked:
 *   - with no boot-argument (0) every rule gives today's value back, whatever the screen, the time, the finger or the boost;
 *   - with the screen on every rule gives today's value back, whatever the boot-argument;
 *   - the M3s' floor: never above the floor it replaces, never under 650000, only after gov_off_after_s seconds (10 by
 *     default, 0 at once, capped at an hour), and today's floor again the moment the screen is on;
 *   - the governor's window: never shorter than the window on, at most 1000 ms, today's while a boost holds;
 *   - the touch period: never shorter than the period on, at most 200 ms, today's with a finger down or an event in the
 *     last second;
 *   - a grid of every input: no rule ever returns more power-hungry a value than today's (a higher floor, a shorter
 *     window, a shorter period).
 */
#include <stdint.h>
#include <stdio.h>

#include "../drivers/power/exynos/suspend/hakios.screen_off.h"

static unsigned long checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

static void
test_floor(void)
{
	/* no gov_off_big_min=: the floor as it is */
	CHECK(soff_big_floor(1794000, 0, true, 1000000, 10) == 1794000, "no arg, off");
	CHECK(soff_big_floor(1794000, 0, false, 0, 10) == 1794000, "no arg, on");
	/* the screen on: the floor as it is */
	CHECK(soff_big_floor(1794000, 650000, false, 1000000, 10) == 1794000, "on");
	/* off, not yet long enough */
	CHECK(soff_big_floor(1794000, 650000, true, 9999, 10) == 1794000, "off 9.999 s");
	CHECK(soff_big_floor(1794000, 650000, true, 10000, 10) == 650000, "off 10 s");
	CHECK(soff_big_floor(1794000, 650000, true, 0, 0) == 650000, "after 0: at once");
	/* never under min-freq, never above the floor it replaces */
	CHECK(soff_big_floor(1794000, 1, true, 20000, 10) == 650000, "under min-freq");
	CHECK(soff_big_floor(1794000, 2314000, true, 20000, 10) == 1794000, "above the floor");
	CHECK(soff_big_floor(650000, 962000, true, 20000, 10) == 650000, "a floor already low");
	CHECK(soff_big_floor(1261000, 962000, true, 20000, 10) == 962000, "between");
	/* the wait is capped at an hour */
	CHECK(soff_big_floor(1794000, 650000, true, 3600000, 100000) == 650000, "after capped");
	CHECK(soff_big_floor(1794000, 650000, true, 3599999, 100000) == 1794000, "after capped, not yet");
	/* no overflow on huge times */
	CHECK(soff_big_floor(1794000, 650000, true, UINT64_MAX, UINT32_MAX) == 650000, "huge");
}

static void
test_window(void)
{
	CHECK(soff_window_ms(40, 0, true, false) == 40, "no arg");
	CHECK(soff_window_ms(40, 200, false, false) == 40, "on");
	CHECK(soff_window_ms(40, 200, true, true) == 40, "boost");
	CHECK(soff_window_ms(40, 200, true, false) == 200, "off");
	CHECK(soff_window_ms(40, 20, true, false) == 40, "never shorter");
	CHECK(soff_window_ms(40, 5000, true, false) == 1000, "capped");
	CHECK(soff_window_ms(40, 1000, true, false) == 1000, "at the cap");
}

static void
test_touch(void)
{
	CHECK(soff_touch_ms(5, 0, true, false, UINT64_MAX) == 5, "no arg");
	CHECK(soff_touch_ms(5, 100, false, false, UINT64_MAX) == 5, "on");
	CHECK(soff_touch_ms(5, 100, true, true, UINT64_MAX) == 5, "finger");
	CHECK(soff_touch_ms(5, 100, true, false, 999) == 5, "recent event");
	CHECK(soff_touch_ms(5, 100, true, false, 1000) == 100, "quiet a second");
	CHECK(soff_touch_ms(5, 2, true, false, UINT64_MAX) == 5, "never shorter");
	CHECK(soff_touch_ms(5, 1000, true, false, UINT64_MAX) == 200, "capped");
}

/* every rule over a grid: never a hungrier value than today's; today's value whenever the screen is on or no arg */
static void
test_grid(void)
{
	static const uint32_t floors[] = { 650000, 962000, 1261000, 1794000, 2314000 };
	static const uint32_t offk[] = { 0, 1, 598000, 650000, 962000, 1794000, 2886000, UINT32_MAX };
	static const uint64_t times[] = { 0, 1, 999, 1000, 9999, 10000, 60000, 3600000, UINT64_MAX };
	static const uint32_t afters[] = { 0, 1, 10, 60, 3600, 3601, UINT32_MAX };
	static const uint32_t ons[] = { 20, 40, 200 };
	static const uint32_t offms[] = { 0, 1, 20, 40, 199, 200, 201, 1000, 1001, UINT32_MAX };
	static const uint32_t tons[] = { 2, 5, 20 };

	for (unsigned s = 0; s < 2; s++) {
		bool off = s != 0;
		for (unsigned a = 0; a < sizeof(floors) / sizeof(floors[0]); a++) {
			for (unsigned b = 0; b < sizeof(offk) / sizeof(offk[0]); b++) {
				for (unsigned c = 0; c < sizeof(times) / sizeof(times[0]); c++) {
					for (unsigned d = 0; d < sizeof(afters) / sizeof(afters[0]); d++) {
						uint32_t f = soff_big_floor(floors[a], offk[b], off, times[c], afters[d]);
						CHECK(f <= floors[a], "floor raised %u -> %u", floors[a], f);
						CHECK(f >= SOFF_BIG_MIN_KHZ || f == floors[a], "under min-freq %u", f);
						CHECK(off && offk[b] != 0 ? 1 : f == floors[a], "changed with the screen on or no arg");
					}
				}
			}
		}
		for (unsigned a = 0; a < sizeof(ons) / sizeof(ons[0]); a++) {
			for (unsigned b = 0; b < sizeof(offms) / sizeof(offms[0]); b++) {
				for (unsigned bo = 0; bo < 2; bo++) {
					uint32_t w = soff_window_ms(ons[a], offms[b], off, bo != 0);
					CHECK(w >= ons[a], "window shortened %u -> %u", ons[a], w);
					CHECK(w <= SOFF_WINDOW_MAX_MS || w == ons[a], "window too long %u", w);
					CHECK(off && offms[b] != 0 && !bo ? 1 : w == ons[a], "window changed on/no arg/boost");
				}
			}
		}
		for (unsigned a = 0; a < sizeof(tons) / sizeof(tons[0]); a++) {
			for (unsigned b = 0; b < sizeof(offms) / sizeof(offms[0]); b++) {
				for (unsigned fd = 0; fd < 2; fd++) {
					for (unsigned c = 0; c < sizeof(times) / sizeof(times[0]); c++) {
						uint32_t t = soff_touch_ms(tons[a], offms[b], off, fd != 0, times[c]);
						CHECK(t >= tons[a], "period shortened %u -> %u", tons[a], t);
						CHECK(t <= SOFF_TOUCH_MAX_MS || t == tons[a], "period too long %u", t);
						CHECK(off && offms[b] != 0 && !fd && times[c] >= SOFF_TOUCH_QUIET_MS ? 1 : t == tons[a],
						    "period changed on/no arg/finger/recent");
					}
				}
			}
		}
	}
}

int
main(void)
{
	test_floor();
	test_window();
	test_touch();
	test_grid();
	printf("screen_off_test: %lu checks, %lu failures\n", checks, failures);
	return failures != 0;
}
