/* SPDX-License-Identifier: MIT-0 */
/*
 * What a microphone's samples say of it, in a few numbers and one word, without keeping a single sample: for the
 * kernel's "abox: mic:" lines (drivers/audio/abox/hakios.exynos_abox.c). Plain C, whole numbers only, no kernel
 * headers (a codec, tools/arch-layers.conf); checked on a computer by tools/mic_test.c (tools/mic-test.sh) with made-up
 * sines and noise.
 *
 * WHY. A phone left alone at night recorded "RMS 2, peak 9" of 32768 on iOS 27 and the question was whether the
 * microphone works. It does, and the numbers say so once they are read: a digital microphone's own noise is about
 * 90 dB under full scale, one step of a 16-bit sample, and IN3L's +8 dB makes that RMS 2 to 3. Noise of that size is
 * Gaussian, so the share of samples that are exactly 0 follows from the RMS alone (0.399 / RMS, a little less for a
 * small RMS): 18 % at RMS 2.2, where the phone counted 18 % in the kernel and 21 % in the plug-in. A path that was
 * broken would say something else: no power or no clock gives nothing but zeroes (the input's high-pass filter takes
 * a stuck level away), a sample shifted down 8 bits gives zeroes in a quiet room, a stuck bit or an idle tone gives
 * few zeroes or far too many for its RMS. The codec's own tone through the same path read RMS 23170, peak 32751 (iOS
 * 16.5, 3 November): full scale, so nothing between the codec and iOS shifts or swaps a sample.
 *
 * THE NUMBERS (48 kHz, 16-bit samples of one microphone):
 *   RMS, peak          of 32768; the RMS is about zero, not about the mean
 *   zeroes             samples exactly 0, in thousandths
 *   crossings          sign changes, as the frequency a pure tone with as many would have (a 1 kHz tone: 1000;
 *                      white noise: half the Nyquist frequency, about 12000)
 *   tilt               the energy of the sample-to-sample difference over the signal's, in thousandths: 2000 for white
 *                      noise, near 0 for a hum or a rumble, 17 for a 1 kHz tone, up to 4000 at the top of the band
 * THE WORD:
 *   nothing    no samples came
 *   zeroes     every sample 0: the path gives nothing (the codec not clocked or not powered, the microphone without
 *              its supply, or a shift that loses everything)
 *   floor      under MIC_LEVEL_FLOOR_RMS with the zeroes and the peak Gaussian noise of that RMS has: a live microphone
 *              in a silent room (its own noise), nothing wrong
 *   faint      under MIC_LEVEL_FLOOR_RMS but not noise-like: a hum, an idle pattern, a stuck bit; look at the tilt
 *   sound      something is heard
 *   clips      more than one sample in a thousand at full scale: the gain is too high for what is heard
 */
#ifndef HAKIOS_MIC_LEVEL_H
#define HAKIOS_MIC_LEVEL_H

#include <stdbool.h>
#include <stdint.h>

#define MIC_LEVEL_FLOOR_RMS     8       /* under this, of 32768: no sound to speak of */
#define MIC_LEVEL_FULL          32760   /* a sample this far out counts as clipped */

struct mic_level {
	uint64_t frames, squares, diffs;
	uint64_t zeroes, crossings, clipped;
	uint32_t peak;
	int32_t last;
};

enum mic_verdict { MIC_NOTHING, MIC_ZEROES, MIC_FLOOR, MIC_FAINT, MIC_SOUND, MIC_CLIPS };

static inline void
mic_level_start(struct mic_level *l)
{
	*l = (struct mic_level){ 0 };
}

static inline void
mic_level_add(struct mic_level *l, int32_t v)
{
	uint32_t a = (uint32_t)(v < 0 ? -v : v);

	if (l->frames != 0) {
		int64_t d = (int64_t)v - l->last;

		l->diffs += (uint64_t)(d * d);
		l->crossings += (v < 0) != (l->last < 0);
	}
	l->frames++;
	l->squares += (uint64_t)((int64_t)v * v);
	l->zeroes += v == 0;
	l->clipped += a >= MIC_LEVEL_FULL;
	l->peak = a > l->peak ? a : l->peak;
	l->last = v;
}

static inline uint64_t
mic_level_isqrt(uint64_t v)
{
	uint64_t r = 0, bit = 1ull << 62;

	while (bit > v) {
		bit >>= 2;
	}
	while (bit != 0) {
		if (v >= r + bit) {
			v -= r + bit;
			r = (r >> 1) + bit;
		} else {
			r >>= 1;
		}
		bit >>= 2;
	}
	return r;
}

/* the RMS in tenths (of 32768.0) */
static inline uint32_t
mic_level_rms10(const struct mic_level *l)
{
	return l->frames != 0 ? (uint32_t)mic_level_isqrt(l->squares * 100 / l->frames) : 0;
}

static inline uint32_t
mic_level_zero_permille(const struct mic_level *l)
{
	return l->frames != 0 ? (uint32_t)(l->zeroes * 1000 / l->frames) : 0;
}

static inline uint32_t
mic_level_crossing_hz(const struct mic_level *l, uint32_t rate)
{
	return l->frames != 0 ? (uint32_t)(l->crossings * rate / (2 * l->frames)) : 0;
}

static inline uint32_t
mic_level_tilt_permille(const struct mic_level *l)
{
	return l->squares != 0 ? (uint32_t)(l->diffs * 1000 / l->squares) : 0;
}

/*
 * The share of exactly-0 samples Gaussian noise of this RMS (in tenths) has once it is rounded to whole steps, in
 * thousandths: the bell's height at 0 over a step, 0.3989 / RMS, less its curvature across the step (1 / (24 RMS^2)).
 */
static inline uint32_t
mic_level_noise_zero_permille(uint32_t rms10)
{
	uint32_t flat, bend;

	if (rms10 < 3) {
		return 1000;
	}
	flat = 3989 / rms10;                            /* 398.9 * 10 / rms10 */
	bend = flat * 100 / (24 * rms10 * rms10);
	flat -= bend;
	return flat > 1000 ? 1000 : flat;
}

static inline enum mic_verdict
mic_level_verdict(const struct mic_level *l)
{
	uint32_t rms10 = mic_level_rms10(l), zeroes = mic_level_zero_permille(l), noise = mic_level_noise_zero_permille(rms10);

	if (l->frames == 0) {
		return MIC_NOTHING;
	}
	if (l->peak == 0) {
		return MIC_ZEROES;
	}
	if (l->clipped * 1000 > l->frames) {
		return MIC_CLIPS;
	}
	if (rms10 >= MIC_LEVEL_FLOOR_RMS * 10) {
		return MIC_SOUND;
	}
	/*
	 * noise-like: within 35 % of the zeroes Gaussian noise of this RMS has, its peak 3 to 8 times its RMS (two levels
	 * that toggle, what a sample shifted down leaves of noise, peak at 1.4), and not all at the bottom of the band
	 */
	if (rms10 >= 5 && zeroes * 100 >= noise * 65 && zeroes * 100 <= noise * 135 && l->peak * 10 >= 3 * rms10 &&
	    l->peak * 10 <= 8 * rms10 && mic_level_tilt_permille(l) >= 200) {
		return MIC_FLOOR;
	}
	return MIC_FAINT;
}

static inline const char *
mic_verdict_name(enum mic_verdict v)
{
	switch (v) {
	case MIC_NOTHING:
		return "nothing came";
	case MIC_ZEROES:
		return "zeroes only: the path gives nothing";
	case MIC_FLOOR:
		return "a live microphone's own noise: a silent room";
	case MIC_FAINT:
		return "faint and not noise-like: a hum, an idle pattern or a stuck bit";
	case MIC_SOUND:
		return "sound";
	case MIC_CLIPS:
		return "clipping: the gain is too high";
	}
	return "?";
}

#endif /* HAKIOS_MIC_LEVEL_H */
