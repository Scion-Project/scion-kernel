// SPDX-License-Identifier: MIT-0
/*
 * tools/camera_pace_test.c: the camera frame worker's arithmetic (userland/src/camera_pace.h) on this machine:
 *   ticks   mach_absolute_time()'s ticks as microseconds on the S9's 26 MHz counter (500/13), on Apple's 24 MHz
 *           (125/3), 1/1, and a timebase given unreduced, where ticks * numer passes 64 bits: exact against 128-bit
 *           arithmetic, and never going back as the ticks go on
 *   pace    cam_pace's steps: up at 72 and 80 C, down only 4 C under each, a temperature not known changes nothing,
 *           never a step outside 1 to 3; the pictures given at each step (30, 15, 10 a second)
 *   idle    cam_idle_stop: stops only after the graph has not run the stream for the whole time, starts again from
 *           nothing when the graph runs, never with 0
 */
#include <stdio.h>
#include <stdlib.h>
#include "camera_pace.h"

static int failures, checks;

#define CHECK(cond, ...) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		printf("FAIL %s:%d: ", __FILE__, __LINE__); \
		printf(__VA_ARGS__); \
		printf("\n"); \
	} \
} while (0)

static uint64_t
exact_us(uint64_t ticks, uint32_t numer, uint32_t denom)
{
	return (uint64_t)((unsigned __int128)ticks * numer / denom / 1000u);
}

static void
test_ticks(void)
{
	static const struct { uint32_t numer, denom; const char *what; uint64_t hz; } tb[] = {
		{ 500, 13, "the S9's 26 MHz", 26000000 }, { 125, 3, "24 MHz", 24000000 }, { 1, 1, "1/1", 1000000000 },
		{ 1000000000, 26000000, "26 MHz unreduced", 26000000 }, { 1000000000, 24000000, "24 MHz unreduced", 24000000 },
	};

	for (size_t i = 0; i < sizeof(tb) / sizeof(tb[0]); i++) {
		/* a second is a million microseconds; an hour, a day, a month and ten years of ticks are exact */
		static const uint64_t seconds[] = { 1, 709, 710, 3600, 86400, 30 * 86400ull, 3650 * 86400ull };
		uint64_t last = 0;

		for (size_t k = 0; k < sizeof(seconds) / sizeof(seconds[0]); k++) {
			uint64_t ticks = seconds[k] * tb[i].hz, us = camera_ticks_to_us(ticks, tb[i].numer, tb[i].denom);

			CHECK(us == seconds[k] * 1000000u, "ticks: %s: %llu s of ticks are %llu us", tb[i].what,
			    (unsigned long long)seconds[k], (unsigned long long)us);
			CHECK(us >= last, "ticks: %s: the clock went back at %llu s", tb[i].what, (unsigned long long)seconds[k]);
			last = us;
		}
		/* odd numbers of ticks, small and large: as 128-bit arithmetic has it */
		for (uint64_t t = 1, n = 0; n < 2000; n++, t = t * 2862933555777941757ull + 3037000493ull) {
			uint64_t ticks = t >> (n % 40);

			if (ticks / tb[i].denom > UINT64_MAX / tb[i].numer / 2) {
				continue;       /* (past what microseconds in 64 bits hold of the unreduced ones) */
			}
			CHECK(camera_ticks_to_us(ticks, tb[i].numer, tb[i].denom) == exact_us(ticks, tb[i].numer, tb[i].denom),
			    "ticks: %s: %llu ticks are %llu us, exactly %llu", tb[i].what, (unsigned long long)ticks,
			    (unsigned long long)camera_ticks_to_us(ticks, tb[i].numer, tb[i].denom),
			    (unsigned long long)exact_us(ticks, tb[i].numer, tb[i].denom));
		}
	}
	CHECK(camera_ticks_to_us(12345, 1, 0) == 0, "ticks: a timebase of 1/0 is not divided by");
}

static void
test_pace(void)
{
	/* a phone heating and cooling: the temperature each second, and the step after it */
	static const struct { int32_t mc; int every; } walk[] = {
		{ 40000, 1 }, { 67999, 1 }, { 68000, 1 }, { 71999, 1 }, { 72000, 2 }, { 75000, 2 }, { 71000, 2 }, { 68000, 2 },
		{ 67999, 1 }, { 70000, 1 }, { 72000, 2 }, { 79999, 2 }, { 80000, 3 }, { 84000, 3 }, { 79000, 3 }, { 76000, 3 },
		{ 75999, 2 }, { 79000, 2 }, { 80000, 3 }, { -273000, 3 }, { 60000, 1 }, { -273000, 1 }, { 85000, 3 }, { 60000, 1 },
		{ 72000, 2 }, { -300000, 2 }, { 2147483647, 3 },
	};
	int every = 1;

	for (size_t i = 0; i < sizeof(walk) / sizeof(walk[0]); i++) {
		every = camera_pace_every(every, walk[i].mc);
		CHECK(every == walk[i].every, "pace: step %zu, %.1f C: a picture each %d frames, should be %d", i, walk[i].mc / 1000.0,
		    every, walk[i].every);
	}
	/* from any step at any temperature: 1, 2 or 3, and no hotter phone gets more pictures than a cooler one */
	for (int from = 1; from <= 3; from++) {
		int last = 1;

		for (int32_t mc = -20000; mc <= 120000; mc += 250) {
			int e = camera_pace_every(from, mc);

			CHECK(e >= 1 && e <= 3, "pace: from %d at %.1f C: a step of %d", from, mc / 1000.0, e);
			CHECK(e >= last, "pace: from %d: fewer frames skipped at %.1f C (%d) than just under it (%d)", from, mc / 1000.0, e,
			    last);
			last = e;
		}
		CHECK(camera_pace_every(from, 67999) == 1 && camera_pace_every(from, 80000) == 3,
		    "pace: from %d: under 68 C every frame, from 80 C every third", from);
	}
	/* the pictures in ten seconds of frames at each step: 300, 150, 100; and never two skipped runs longer than the step */
	for (int e = 1; e <= 3; e++) {
		unsigned given = 0, gap = 0, worst = 0;

		for (uint64_t frame = 1; frame <= 300; frame++) {
			if (camera_pace_picture(e, frame)) {
				given++;
				gap = 0;
			} else {
				gap++;
				worst = gap > worst ? gap : worst;
			}
		}
		CHECK(given == 300u / (unsigned)e && worst == (unsigned)e - 1, "pace: a picture each %d frames: %u of 300 given, the "
		    "longest run without one %u", e, given, worst);
	}
	CHECK(camera_pace_picture(0, 7) && camera_pace_picture(-1, 7), "pace: a step under 1 gives every picture");
}

static void
test_idle(void)
{
	uint64_t since = 0, now = 5000;
	int stopped_at = -1;

	/* never with 0 (today's worker), however long the graph is away */
	for (int i = 0; i < 1000; i++) {
		CHECK(!camera_idle_step(&since, false, now + (uint64_t)i * 33, 0), "idle: stopped with cam_idle_stop=0");
	}
	/* the graph running: never, and the count is cleared */
	since = 123;
	CHECK(!camera_idle_step(&since, true, now, 3000) && since == 0, "idle: a running graph did not clear the count");
	/* away for 3000 ms at 30 frames a second: stops at the first frame 3000 ms after the first one seen away */
	for (int i = 0; i < 200 && stopped_at < 0; i++) {
		if (camera_idle_step(&since, false, now + (uint64_t)i * 33, 3000)) {
			stopped_at = i;
		}
	}
	CHECK(stopped_at == 91, "idle: stopped at frame %d of the graph's absence, should be 91 (3003 ms)", stopped_at);
	/* away for 2 s, back for a frame, away again: the count starts again */
	since = 0;
	stopped_at = -1;
	for (int i = 0; i < 300 && stopped_at < 0; i++) {
		if (camera_idle_step(&since, i == 60, now + (uint64_t)i * 33, 3000)) {
			stopped_at = i;
		}
	}
	CHECK(stopped_at == 61 + 91, "idle: with the graph back at frame 60, stopped at %d, should be 152", stopped_at);
	/* a clock at 0 (the first millisecond of a boot) is still a time the count can start from */
	since = 0;
	CHECK(!camera_idle_step(&since, false, 0, 3000) && since != 0, "idle: the count did not start at time 0");
	CHECK(camera_idle_step(&since, false, 3001, 3000), "idle: did not stop 3001 ms after time 0");
}

int
main(void)
{
	test_ticks();
	test_pace();
	test_idle();
	printf("camera_pace_test: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
