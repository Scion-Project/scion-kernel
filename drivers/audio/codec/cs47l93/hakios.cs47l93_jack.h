/* SPDX-License-Identifier: MIT-0 */
/*
 * The Galaxy S9's headphone jack as the CS47L93's driver reads it (drivers/audio/codec/cs47l93/hakios.cs47l93.c, cs47l93_hp=1):
 * what one read of IRQ1_RAW_STATUS_7 says, how a change is taken (debounced), and the headphone output's volume and
 * its hard cap. Plain C with no kernel headers (a codec, tools/arch-layers.conf), checked on a computer by
 * tools/audio_route_test.c (tools/audio-route-test.sh) against the register values phones have logged.
 *
 * The jack. Step 3 puts the clamp in mode 8 (JD1 low and JD2 low) and debounces JD1 and JD2; from then on a jack is in
 * when IRQ1_RAW_STATUS_7's MICD_CLAMP_RISE (bit 4) reads 0. Logged on phones with nothing plugged in: 021a (the
 * console's "cs47l93: 3: the jack: IRQ1_RAW_STATUS_7 021a: nothing plugged in", in two boots' logs of iOS 27).
 * No phone has logged a value with something plugged in yet.
 *
 * A change is taken once the same state has been read three times in a row (a read every 100 ms: 300 ms), so a jack
 * that is half in, or bounces while it goes in, does not switch the output on and off.
 *
 * The volume. OUT2's digital volume (DAC_DIGITAL_VOLUME_2L/2R [7:0]) is 0x80 for 0 dB, 0.5 dB a step. The headphones
 * start at CS47L93_HP_VOL_DEFAULT (-12 dB), and cs47l93_hp_vol= cannot take them above CS47L93_HP_VOL_MAX (-6 dB): what
 * iOS plays (its own volume already in the samples, ABOX's below_gain() after it) is never louder than full scale less
 * 6 dB at the jack, whatever the boot-args say. A larger value is refused, not clamped: the default stays.
 */
#ifndef HAKIOS_CS47L93_JACK_H
#define HAKIOS_CS47L93_JACK_H

#include <stdbool.h>
#include <stdint.h>

#define CS47L93_IRQ1_RAW_STATUS_7       0x1886  /* JD1_RISE 0, JD1_FALL 1, MICD_CLAMP_RISE 4, MICD_CLAMP_FALL 5 */
#define CS47L93_CLAMP_RISE              0x0010
#define CS47L93_JACK_SAME_READS         3       /* the same state read this many times in a row: a change */

#define CS47L93_HP_VOL_0DB              0x80u   /* OUT2's digital volume: 0 dB, 0.5 dB a step */
#define CS47L93_HP_VOL_DEFAULT          0x68u   /* -12 dB */
#define CS47L93_HP_VOL_MAX              0x74u   /* -6 dB: the hard cap */

/* one read of IRQ1_RAW_STATUS_7: something is in the jack */
static inline bool
cs47l93_jack_in(uint16_t raw)
{
	return (raw & CS47L93_CLAMP_RISE) == 0;
}

/* the jack's watch: the state taken, the last read, how many reads before it said the same */
struct cs47l93_jack {
	bool state;                     /* what the driver acts on */
	bool seen;                      /* the last read */
	unsigned same;                  /* reads since `seen' changed, not counting the first */
};

static inline void
cs47l93_jack_start(struct cs47l93_jack *j, bool in)
{
	j->state = in;
	j->seen = in;
	j->same = 0;
}

/* One read (every 100 ms). True when it changes the state taken, which j->state then holds. */
static inline bool
cs47l93_jack_read(struct cs47l93_jack *j, uint16_t raw)
{
	bool in = cs47l93_jack_in(raw);

	j->same = in == j->seen ? j->same + 1 : 0;
	j->seen = in;
	if (in != j->state && j->same >= CS47L93_JACK_SAME_READS - 1) {
		j->state = in;
		return true;
	}
	return false;
}

/* cs47l93_hp_vol=V: taken only up to the cap; true when V is used */
static inline bool
cs47l93_hp_vol_ok(uint32_t v)
{
	return v <= CS47L93_HP_VOL_MAX;
}

/* OUT2's volume in tenths of a dB (for the log): 0x68 -> -120 */
static inline int
cs47l93_hp_vol_tenths_db(uint32_t v)
{
	return ((int)v - (int)CS47L93_HP_VOL_0DB) * 5;
}

#endif /* HAKIOS_CS47L93_JACK_H */
