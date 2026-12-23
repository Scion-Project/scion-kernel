// SPDX-License-Identifier: MIT-0
/*
 * drivers/audio/hakios.sound_feed.h on a computer (tools/sound-feed-test.sh, under the sanitizers): beside the lines the
 * Galaxy S9's driver ran before the header took their place, on the same made-up sound, sample for sample, over every
 * volume, and with the ring's counters running over their end. Then the script builds this against copies of the header
 * with one mistake in each, and each must make it fail.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.sound_feed.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

/* ---- the S9's own lines, as hakios.exynos_abox.c had them on 22 December (MIT-0, this project's) ---- */
#define SINK_FRAMES     16384u
#define PERIOD_FRAMES   960
static int16_t sink_ring[SINK_FRAMES * 2];
static volatile uint32_t sink_head, sink_tail;
static uint32_t old_peak;

static uint32_t
old_sink(const int16_t *frames, uint32_t count)
{
	uint32_t head = sink_head, room = SINK_FRAMES - (head - sink_tail), taken = count < room ? count : room, peak = 0;

	for (uint32_t i = 0; i < taken; i++) {
		int32_t l = frames[2 * i], r = frames[2 * i + 1];
		uint32_t al = (uint32_t)(l < 0 ? -l : l), ar = (uint32_t)(r < 0 ? -r : r);

		sink_ring[2 * ((head + i) % SINK_FRAMES)] = (int16_t)l;
		sink_ring[2 * ((head + i) % SINK_FRAMES) + 1] = (int16_t)r;
		peak = al > peak ? al : peak;
		peak = ar > peak ? ar : peak;
	}
	sink_head = head + taken;
	old_peak = peak;
	return taken;
}

static const int16_t quarter[13] = { 0, 428, 848, 1254, 1638, 1995, 2317, 2600, 2838, 3028, 3165, 3249, 3277 };
static uint32_t tone_phase;

static int16_t
old_tone(void)
{
	uint32_t k = tone_phase++ % 48;

	return k <= 12 ? quarter[k] : k <= 24 ? quarter[24 - k] : k <= 36 ? (int16_t)-quarter[k - 24] : (int16_t)-quarter[48 - k];
}

static const uint16_t db_whole[20] = { 65535, 58409, 52057, 46396, 41350, 36854, 32846, 29274, 26090, 23253, 20724, 18471,
	                               16462, 14672, 13076, 11654, 10387, 9257, 8250, 7353 };
static const uint16_t db_eighth[8] = { 65535, 64600, 63677, 62767, 61870, 60986, 60115, 59256 };

static uint32_t
old_gain(uint32_t below)
{
	uint32_t g = (uint32_t)db_whole[(below % 160) / 8] * db_eighth[below % 8] >> 16;

	for (uint32_t tens = below / 160; tens != 0 && g != 0; tens--) {
		g /= 10;
	}
	return below == 0 ? 65536 : g;
}

static int16_t period_buf[PERIOD_FRAMES * 2];
static uint32_t
old_period(uint32_t sink_below)
{
	uint32_t tail = sink_tail, have = sink_head - tail, n;

	n = have < PERIOD_FRAMES ? have : PERIOD_FRAMES;
	for (uint32_t i = 0; i < n; i++) {
		period_buf[2 * i] = sink_ring[2 * ((tail + i) % SINK_FRAMES)];
		period_buf[2 * i + 1] = sink_ring[2 * ((tail + i) % SINK_FRAMES) + 1];
	}
	sink_tail = tail + n;
	if (sink_below != 0) {
		uint32_t g = old_gain(sink_below);

		for (uint32_t i = 0; i < 2 * n; i++) {
			period_buf[i] = (int16_t)(((int32_t)period_buf[i] * (int32_t)g) >> 16);
		}
	}
	return n;
}

int
main(void)
{
	int16_t *ring = calloc(SINK_FRAMES, 4), said[2 * 2400], now[2 * PERIOD_FRAMES + 2];
	struct sound_feed feed = { ring, SINK_FRAMES, 0xffffd000u, 0xffffd000u };
	uint32_t phase = 0, seed = 1;
	unsigned long heard = 0;
	bool full = false, dry = false;

	for (int i = 0; i < 480; i++) {
		CHECK(sound_tone(&phase) == old_tone(), "the tone");
	}
	for (uint32_t below = 0; below <= 2000; below++) {
		CHECK(sound_below_gain(below) == old_gain(below), "the volume");
	}
	sink_head = sink_tail = 0xffffd000u;    /* the counters run over their end on the way */
	for (int round = 0; round < 6000; round++) {
		uint32_t count, peak = 1, a, b, below = (uint32_t)round % 3 == 0 ? 0 : (uint32_t)round % 720;

		seed = seed * 1103515245 + 12345;
		count = (seed >> 16) % ((round / 500) % 2 ? 2400 : 900);
		for (uint32_t i = 0; i < 2 * count; i++) {
			seed = seed * 1103515245 + 12345;
			said[i] = (int16_t)(seed >> 16);
		}
		a = old_sink(said, count);
		b = sound_feed_put(&feed, said, count, &peak);
		CHECK(a == b && peak == old_peak, "as many frames taken, and the same peak");
		full |= a < count;
		now[2 * PERIOD_FRAMES] = 0x5a5a;
		a = old_period(below);
		b = sound_feed_take(&feed, now, PERIOD_FRAMES);
		sound_turn_down(now, 2 * b, below);
		CHECK(a == b && memcmp(now, period_buf, a * 4) == 0 && now[2 * PERIOD_FRAMES] == 0x5a5a, "the same period");
		dry |= a < PERIOD_FRAMES;
		heard += a;
	}
	CHECK(full && dry && heard > 1000000, "a full ring and a dry one were among them");
	CHECK(feed.head == sink_head && feed.tail == sink_tail && feed.head < 0xffffd000u, "the counters went over their end");
	free(ring);
	printf("sound_feed_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
