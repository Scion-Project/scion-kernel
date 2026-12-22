/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/anim_floor_test.c: drivers/power/exynos/cpufreq/hakios.anim_floor.h on a computer, under the address and
 * undefined-behaviour sanitizers (tools/anim-floor-test.sh). The A55s' floor while the screen animates (Galaxy S9).
 *
 * What is checked:
 *   - no gov_frame_lit= (0): never a floor and never a wake, whatever the frames, the touch or the hold;
 *   - the floor asked for is within cpucl0's own limits (455000 to 1950000) whatever the argument;
 *   - a floor only while frames are moving (the last moving frame within the hold) or a touch boost holds;
 *   - an idle screen (frames 100 ms apart) is not moving: no floor, no wake;
 *   - the hold is 20 to 1000 ms, 100 when not given; the edge is inclusive; no overflow on huge times;
 *   - the wake: once per animation (the first moving frame after the floor lapsed), not once per frame;
 *   - a played-out animation: the floor is on from the second frame to hold ms after the last, and off after;
 *   - a grid of every input: the answer is 0 or the clamped argument, never anything else.
 * ANIM_FLOOR_BREAK=N builds a deliberately wrong header rule into the test's own copy (tools/anim-floor-test.sh runs each
 * and expects a failure).
 */
#include <stdint.h>
#include <stdio.h>

#include "../drivers/power/exynos/cpufreq/hakios.anim_floor.h"

static unsigned long checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

/* the rules under test, or a broken variant of one (ANIM_FLOOR_BREAK) */
static uint32_t
T_floor(uint32_t want, uint64_t since, uint32_t hold, bool touch)
{
#if ANIM_FLOOR_BREAK == 1               /* an idle screen keeps the floor: the hold ignored */
	(void)since; (void)hold; (void)touch;
	return anim_lit_arg(want);
#elif ANIM_FLOOR_BREAK == 2             /* the argument not clamped */
	return anim_lit_floor(want, since, hold, touch) != 0 ? want : 0;
#elif ANIM_FLOOR_BREAK == 3             /* on although off: a default rate when no argument */
	return anim_lit_floor(want == 0 ? 1794000 : want, since, hold, touch);
#elif ANIM_FLOOR_BREAK == 4             /* the touch ignored */
	(void)touch;
	return anim_lit_floor(want, since, hold, false);
#elif ANIM_FLOOR_BREAK == 5             /* the edge exclusive */
	return anim_lit_floor(want, since == ANIM_NEVER ? since : since + 1, hold, touch);
#else
	return anim_lit_floor(want, since, hold, touch);
#endif
}

static bool
T_wake(uint32_t want, uint64_t gap, uint32_t moving, uint64_t since, uint32_t hold)
{
#if ANIM_FLOOR_BREAK == 6               /* a wake for every moving frame */
	(void)since; (void)hold;
	return anim_lit_arg(want) != 0 && anim_frame_moving(gap, moving);
#elif ANIM_FLOOR_BREAK == 7             /* a wake for an idle screen's frames */
	(void)gap; (void)moving;
	return anim_lit_arg(want) != 0 && (since == ANIM_NEVER || since > anim_hold_arg(hold));
#else
	return anim_wake(want, gap, moving, since, hold);
#endif
}

static void
test_args(void)
{
	CHECK(anim_lit_arg(0) == 0, "0 is off");
	CHECK(anim_lit_arg(1) == 455000, "under min-freq");
	CHECK(anim_lit_arg(454999) == 455000, "just under");
	CHECK(anim_lit_arg(455000) == 455000, "min-freq");
	CHECK(anim_lit_arg(1794000) == 1794000, "a level");
	CHECK(anim_lit_arg(1950000) == 1950000, "max-freq");
	CHECK(anim_lit_arg(1950001) == 1950000, "over max-freq");
	CHECK(anim_lit_arg(UINT32_MAX) == 1950000, "huge");
	CHECK(anim_hold_arg(0) == 100, "hold default");
	CHECK(anim_hold_arg(1) == 20, "hold min");
	CHECK(anim_hold_arg(20) == 20 && anim_hold_arg(300) == 300 && anim_hold_arg(1000) == 1000, "hold as given");
	CHECK(anim_hold_arg(1001) == 1000 && anim_hold_arg(UINT32_MAX) == 1000, "hold max");
	CHECK(anim_frame_moving(16, 50) && anim_frame_moving(50, 50) && !anim_frame_moving(51, 50), "moving edge");
	CHECK(!anim_frame_moving(100, 50) && !anim_frame_moving(UINT64_MAX, 50), "idle frames");
}

static void
test_floor(void)
{
	/* off */
	CHECK(T_floor(0, 0, 100, true) == 0, "off, touch");
	CHECK(T_floor(0, 0, 100, false) == 0, "off, moving");
	CHECK(T_floor(0, ANIM_NEVER, 0, false) == 0, "off, never");
	/* on: moving */
	CHECK(T_floor(1794000, 0, 100, false) == 1794000, "moving now");
	CHECK(T_floor(1794000, 100, 100, false) == 1794000, "at the hold's end");
	CHECK(T_floor(1794000, 101, 100, false) == 0, "past the hold");
	CHECK(T_floor(1794000, ANIM_NEVER, 100, false) == 0, "no moving frame yet");
	CHECK(T_floor(1794000, UINT64_MAX - 1, 100, false) == 0, "ages ago");
	CHECK(T_floor(1794000, 50, 0, false) == 1794000, "default hold");
	CHECK(T_floor(1794000, 101, 0, false) == 0, "default hold, past");
	CHECK(T_floor(1794000, 1000, 5000, false) == 1794000, "hold capped at 1000: at");
	CHECK(T_floor(1794000, 1001, 5000, false) == 0, "hold capped at 1000: past");
	CHECK(T_floor(1794000, 21, 1, false) == 0, "hold at least 20: past");
	CHECK(T_floor(1794000, 20, 1, false) == 1794000, "hold at least 20: at");
	/* on: touch */
	CHECK(T_floor(1794000, ANIM_NEVER, 100, true) == 1794000, "touch, no frames");
	CHECK(T_floor(1794000, 5000, 100, true) == 1794000, "touch, frames long ago");
	/* the argument clamped */
	CHECK(T_floor(3000000, 0, 100, false) == 1950000, "over max-freq");
	CHECK(T_floor(100, 0, 100, false) == 455000, "under min-freq");
	CHECK(T_floor(UINT32_MAX, 0, 100, true) == 1950000, "huge, touch");
}

static void
test_wake(void)
{
	CHECK(!T_wake(0, 16, 50, ANIM_NEVER, 100), "off");
	CHECK(T_wake(1794000, 16, 50, ANIM_NEVER, 100), "the first moving frame ever");
	CHECK(T_wake(1794000, 16, 50, 101, 100), "the first moving frame after the floor lapsed");
	CHECK(!T_wake(1794000, 16, 50, 16, 100), "a frame of a running animation");
	CHECK(!T_wake(1794000, 16, 50, 100, 100), "at the hold's end: still holding");
	CHECK(!T_wake(1794000, 100, 50, ANIM_NEVER, 100), "an idle screen's frame");
	CHECK(!T_wake(1794000, 100, 50, 5000, 100), "an idle screen's frame, later");
	CHECK(!T_wake(1794000, 51, 50, 5000, 100), "just not moving");
	CHECK(T_wake(1794000, 50, 50, 5000, 100), "just moving");
}

/* frames at the times given (ms): the floor on from the second frame of a run to hold ms after its last, wakes once a run */
static void
test_played(void)
{
	static const uint64_t frames[] = { 1000, 1100, 1200, 1300, 1316, 1333, 1350, 1366, 1383, 1400, 1500, 1600, 2000, 2016, 2033 };
	uint64_t last = 0, moving_last = ANIM_NEVER;
	unsigned wakes = 0, n = sizeof(frames) / sizeof(frames[0]), next = 0;
	uint64_t on_ms = 0;

	for (uint64_t t = 900; t < 2400; t++) {
		uint64_t since = moving_last == ANIM_NEVER ? ANIM_NEVER : t - moving_last;

		if (next < n && frames[next] == t) {
			uint64_t gap = last == 0 ? UINT64_MAX : t - last;

			if (T_wake(1794000, gap, 50, since, 100)) {
				wakes++;
			}
			if (anim_frame_moving(gap, 50)) {
				moving_last = t;
				since = 0;
			}
			last = t;
			next++;
		}
		bool on = T_floor(1794000, since, 100, false) != 0;
		on_ms += on;
		/* idle frames (100 ms apart) up to 1300: off; moving from 1316 to 1400, held to 1500; off; moving 2016-2033, held to 2133 */
		bool want = (t >= 1316 && t <= 1500) || (t >= 2016 && t <= 2133);
		CHECK(on == want, "t %llu: floor %d, wanted %d", (unsigned long long)t, on, want);
	}
	CHECK(wakes == 2, "%u wakes for two animations", wakes);
	CHECK(on_ms == (1500 - 1316 + 1) + (2133 - 2016 + 1), "floor on %llu ms", (unsigned long long)on_ms);
}

static void
test_grid(void)
{
	static const uint32_t wants[] = { 0, 1, 455000, 949000, 1690000, 1794000, 1950000, 1950001, 2886000, UINT32_MAX };
	static const uint64_t sinces[] = { 0, 1, 19, 20, 21, 99, 100, 101, 999, 1000, 1001, 100000, UINT64_MAX - 1, ANIM_NEVER };
	static const uint32_t holds[] = { 0, 1, 20, 21, 100, 300, 1000, 1001, UINT32_MAX };

	for (unsigned w = 0; w < sizeof(wants) / sizeof(wants[0]); w++) {
		for (unsigned s = 0; s < sizeof(sinces) / sizeof(sinces[0]); s++) {
			for (unsigned h = 0; h < sizeof(holds) / sizeof(holds[0]); h++) {
				for (int touch = 0; touch < 2; touch++) {
					uint32_t f = T_floor(wants[w], sinces[s], holds[h], touch);
					uint32_t arg = anim_lit_arg(wants[w]);
					bool held = sinces[s] != ANIM_NEVER && sinces[s] <= anim_hold_arg(holds[h]);

					CHECK(f == 0 || f == arg, "%u %llu %u %d: %u is neither 0 nor %u", wants[w],
					    (unsigned long long)sinces[s], holds[h], touch, f, arg);
					CHECK(f == 0 || (f >= ANIM_LIT_MIN_KHZ && f <= ANIM_LIT_MAX_KHZ), "outside the limits: %u", f);
					CHECK((f != 0) == (arg != 0 && (touch || held)), "%u %llu %u %d: on %d", wants[w],
					    (unsigned long long)sinces[s], holds[h], touch, f != 0);
					for (uint64_t gap = 0; gap < 120; gap += 7) {
						bool wk = T_wake(wants[w], gap, 50, sinces[s], holds[h]);

						CHECK(wk == (arg != 0 && gap <= 50 && !held), "wake %u gap %llu since %llu hold %u: %d",
						    wants[w], (unsigned long long)gap, (unsigned long long)sinces[s], holds[h], wk);
					}
				}
			}
		}
	}
}

int
main(void)
{
	test_args();
	test_floor();
	test_wake();
	test_played();
	test_grid();
	printf("anim_floor_test: %lu checks, %lu failed\n", checks, failures);
	return failures != 0;
}
