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
 *   worker  what the worker decided inline before it was taken apart (worker(), 18 Dec), as it was written there (OLD_*
 *           below), against the header's functions it now calls: a frame's header, a failed read(), the ISP's zoom, which
 *           outputs a frame goes to -- the same answer for every input tried (each field at its edges, and at random)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

/* ---- worker(): the decisions as they were written inline in it (userland/src/camera_device.c before 18 Dec) ---- */

#define OLD_HEADER_BAD(head, head_size) ((head).header_bytes < (head_size) || (head).header_bytes > 4096 || \
	(head).height == 0 || (head).width == 0 || (head).stride < (head).width || (uint64_t)(head).stride * (head).height > (64u << 20))
#define OLD_READ_FAILURE(n, e) ((n) < 0 && (e) == EAGAIN ? 0 : 1)
#define OLD_MAX_ZOOM 16
#define OLD_TELE_LENS_ZOOM 2.0f

struct old_head { uint32_t header_bytes, width, height, stride; };

static void
old_zoom(float s_zoom, bool on_tele, bool stand_in, float fallback_zoom, float *zoom, float *lens_zoom)
{
	*zoom = s_zoom;
	*lens_zoom = 0;
	if (on_tele) {
		*lens_zoom = OLD_TELE_LENS_ZOOM;
		*zoom = s_zoom / OLD_TELE_LENS_ZOOM < 1 ? 1 : s_zoom / OLD_TELE_LENS_ZOOM;
	} else if (stand_in) {
		*zoom = s_zoom * fallback_zoom > OLD_MAX_ZOOM ? OLD_MAX_ZOOM : s_zoom * fallback_zoom;
	}
}

static bool
old_output_gets(bool handler, bool config, bool enabled, int i, bool still, unsigned stills_wanted, bool picture)
{
	if (!handler || !config || !(enabled || i == 0)) {
		return false;
	}
	if (still && stills_wanted == 0) {
		return false;
	}
	if (!still && !picture) {
		return false;
	}
	return true;
}

static uint32_t rnd_state = 1;

static uint32_t
rnd32(void)
{
	rnd_state ^= rnd_state << 13;
	rnd_state ^= rnd_state >> 17;
	rnd_state ^= rnd_state << 5;
	return rnd_state;
}

static void
test_worker(void)
{
	static const uint32_t edge[] = { 0, 1, 2, 63, 64, 65, 72, 96, 4095, 4096, 4097, 8192, 65535, 65536, 1u << 20, 1u << 26,
	    (1u << 26) + 1, 0x7fffffff, 0xffffffff };
	const size_t ne = sizeof(edge) / sizeof(edge[0]);
	unsigned differ = 0;

	/* a frame's header: every field at every edge (the head's own size 96, as the S9's struct), then at random */
	for (size_t a = 0; a < ne; a++) {
		for (size_t b = 0; b < ne; b++) {
			for (size_t c = 0; c < ne; c++) {
				for (size_t d = 0; d < ne; d++) {
					struct old_head h = { edge[a], edge[b], edge[c], edge[d] };

					differ += OLD_HEADER_BAD(h, 96) != camera_header_bad(h.header_bytes, 96, h.width, h.height, h.stride);
				}
			}
		}
	}
	for (int i = 0; i < 1000000; i++) {
		struct old_head h = { rnd32() % 8192, rnd32() % 9000, rnd32() % 9000, rnd32() % 12000 };

		differ += OLD_HEADER_BAD(h, 96) != camera_header_bad(h.header_bytes, 96, h.width, h.height, h.stride);
	}
	CHECK(differ == 0, "worker: the header check differs from worker()'s in %u cases", differ);
	/* a failed read() */
	static const ssize_t ns[] = { -1, 0, 1, 95, 96, 97, 1 << 20 };
	static const int errs[] = { 0, EAGAIN, EIO, EINTR, EINVAL };

	differ = 0;
	for (size_t i = 0; i < sizeof(ns) / sizeof(ns[0]); i++) {
		for (size_t j = 0; j < sizeof(errs) / sizeof(errs[0]); j++) {
			differ += OLD_READ_FAILURE(ns[i], errs[j]) != camera_read_failure(ns[i], errs[j]);
		}
	}
	CHECK(differ == 0, "worker: a failed read() counted unlike worker()'s in %u cases", differ);
	/* the zoom, to the bit */
	differ = 0;
	for (int i = 0; i < 200000; i++) {
		float z = i < 1000 ? 0.5f + i * 0.02f : 1 + (float)(rnd32() % 100000) / 4000, fb = 1 + (float)(rnd32() % 4000) / 1000;
		bool tele = rnd32() & 1, stand = rnd32() & 1;
		float oz, ol, nz, nl;

		old_zoom(z, tele, stand, fb, &oz, &ol);
		camera_frame_zoom(z, tele, stand, fb, OLD_TELE_LENS_ZOOM, OLD_MAX_ZOOM, &nz, &nl);
		differ += memcmp(&oz, &nz, sizeof(oz)) != 0 || memcmp(&ol, &nl, sizeof(ol)) != 0;
	}
	CHECK(differ == 0, "worker: the ISP's zoom differs from worker()'s in %u cases", differ);
	/* which lens: what worker() did at 2x and 1.9x where the kernel says nothing, and the Pixel 10's */
	CHECK(camera_tele_lens(false, 447) == 2 && camera_tele_lens(true, 0) == 2 && camera_tele_lens(true, 109) == 2 && camera_tele_lens(true, 2001) == 2 &&
	    camera_tele_lens(true, 447) == 4.47f && camera_tele_lens(true, -5) == 2, "worker: the telephoto's lens");
	differ = 0;
	for (int i = 0; i < 16000; i++) {
		float z = i * 0.001f + 0.0005f;

		differ += camera_on_tele(z, false, 2) != (z >= 2.0f) || camera_on_tele(z, true, 2) != (z >= 1.9f);
		differ += camera_on_tele(z, false, 4.47f) != (z >= 4.47f) || (camera_on_tele(z, false, 4.47f) && !camera_on_tele(z, true, 4.47f));
	}
	CHECK(differ == 0 && camera_on_tele(4.3f, true, 4.47f) && !camera_on_tele(4.2f, true, 4.47f), "worker: the lens for a zoom, %u differ", differ);
	/* the outputs: every combination */
	differ = 0;
	for (unsigned m = 0; m < 64; m++) {
		for (int i = 0; i < 3; i++) {
			for (unsigned sw = 0; sw < 3; sw++) {
				bool h = m & 1, c = m & 2, e = m & 4, st = m & 8, p = m & 16;

				differ += old_output_gets(h, c, e, i, st, sw, p) != camera_output_gets(h && c, e, i, st, sw, p);
			}
		}
	}
	CHECK(differ == 0, "worker: the outputs a frame goes to differ from worker()'s in %u cases", differ);
}

int
main(void)
{
	test_ticks();
	test_pace();
	test_idle();
	test_worker();
	printf("camera_pace_test: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
