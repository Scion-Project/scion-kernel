/* SPDX-License-Identifier: MIT-0 */
/*
 * What every phone's speaker feeder does with iOS's sound before the speakers' guard (hakios.guard.c), once: the ring
 * between the writer of /dev/hakios-audio, who must not wait, and the feeder; iOS's volume, taken off the samples; and the
 * test tone. Used by the Galaxy S9's (abox/hakios.exynos_abox.c, where these lines come from) and the Pixel 10's
 * (aoc/hakios.lga_sound_play.c). Plain C, whole numbers, no kernel headers: tools/sound-feed-test.sh runs it beside the lines
 * the S9 ran before they were shared.
 *
 * Stereo frames of 16-bit samples, left first. One writer, one reader; the ring's size is a power of two, its two counters
 * run on and wrap.
 */
#ifndef HAKIOS_SOUND_FEED_H
#define HAKIOS_SOUND_FEED_H

#include <stdint.h>

struct sound_feed {
	int16_t *ring;                          /* size frames */
	uint32_t size;
	volatile uint32_t head, tail;           /* frames put in, frames taken, since the start */
};

/* as many frames as there is room for; *peak: the largest sample of those */
static inline uint32_t
sound_feed_put(struct sound_feed *f, const int16_t *frames, uint32_t count, uint32_t *peak)
{
	uint32_t head = f->head, room = f->size - (head - f->tail), taken = count < room ? count : room, most = 0;

	for (uint32_t i = 0; i < taken; i++) {
		int32_t l = frames[2 * i], r = frames[2 * i + 1];
		uint32_t al = (uint32_t)(l < 0 ? -l : l), ar = (uint32_t)(r < 0 ? -r : r);

		f->ring[2 * ((head + i) % f->size)] = (int16_t)l;
		f->ring[2 * ((head + i) % f->size) + 1] = (int16_t)r;
		most = al > most ? al : most;
		most = ar > most ? ar : most;
	}
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	f->head = head + taken;
	*peak = most;
	return taken;
}

/* as many frames as there are, `count' at most */
static inline uint32_t
sound_feed_take(struct sound_feed *f, int16_t *frames, uint32_t count)
{
	uint32_t tail = f->tail, have = f->head - tail, n;

	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	n = have < count ? have : count;
	for (uint32_t i = 0; i < n; i++) {
		frames[2 * i] = f->ring[2 * ((tail + i) % f->size)];
		frames[2 * i + 1] = f->ring[2 * ((tail + i) % f->size) + 1];
	}
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	f->tail = tail + n;
	return n;
}

/*
 * iOS's volume: `below' eighths of a dB under the loudest (sys/hakios.audio.h) as a factor, 10^(-below/160) in Q16, from a
 * table of whole dBs, one of eighths, and a tenth for every 20 dB.
 */
static inline uint32_t
sound_below_gain(uint32_t below)
{
	static const uint16_t whole[20] = { 65535, 58409, 52057, 46396, 41350, 36854, 32846, 29274, 26090, 23253, 20724, 18471,
		                            16462, 14672, 13076, 11654, 10387, 9257, 8250, 7353 };
	static const uint16_t eighth[8] = { 65535, 64600, 63677, 62767, 61870, 60986, 60115, 59256 };
	uint32_t g = (uint32_t)whole[(below % 160) / 8] * eighth[below % 8] >> 16;

	for (uint32_t tens = below / 160; tens != 0 && g != 0; tens--) {
		g /= 10;
	}
	return below == 0 ? 65536 : g;
}

static inline void
sound_turn_down(int16_t *samples, uint32_t count, uint32_t below)
{
	uint32_t g = sound_below_gain(below);

	for (uint32_t i = 0; below != 0 && i < count; i++) {
		samples[i] = (int16_t)(((int32_t)samples[i] * (int32_t)g) >> 16);
	}
}

/* a 1 kHz sine at -20 dBFS, 48 samples a cycle at 48 kHz: the next sample of it */
static inline int16_t
sound_tone(uint32_t *phase)
{
	static const int16_t quarter[13] = { 0, 428, 848, 1254, 1638, 1995, 2317, 2600, 2838, 3028, 3165, 3249, 3277 };
	uint32_t k = (*phase)++ % 48;

	return k <= 12 ? quarter[k] : k <= 24 ? quarter[24 - k] : k <= 36 ? (int16_t)-quarter[k - 24] : (int16_t)-quarter[48 - k];
}

#endif /* HAKIOS_SOUND_FEED_H */
