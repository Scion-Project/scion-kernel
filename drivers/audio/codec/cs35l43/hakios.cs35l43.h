/* SPDX-License-Identifier: MIT-0 */
/*
 * Cirrus Logic's CS35L43 speaker amplifier (the Pixel 10 has two) in plain C with no kernel headers, so that
 * tools/cs35l43_test.c runs it against a model of the chip on a computer (tools/cs35l43-test.sh). It keeps no state
 * and says nothing; the phone's driver gives it the SPI bus and holds the chip's reset.
 *
 *   cs35l43_look()    which chip it is and how it stands. Reads only
 *   cs35l43_setup()   off, muted, its gains and limits set and read back, its port waiting for a clock it does not make
 *   cs35l43_ready()   the chip on, its output stage still off: refused unless the caps are still in the chip and its PLL
 *                     has locked to the port's bit clock
 *   cs35l43_open()    then the output stage, muted, and the volume after it. Two halves, so that of two amplifiers neither
 *                     opens before both are known to be well
 *   cs35l43_stop()    muted, the output stage off, the chip off
 *   cs35l43_check()   NULL while no protection has tripped, else which one
 *
 * A message is ten bytes: the register's address (its top bit set to read), two bytes of nothing, the value; all most
 * significant byte first. SPI mode 0, at most 4 MHz while the chip's PLL is not running.
 *
 * The speaker's protection. On Android a program of Cirrus's in the amplifier's DSP models the speaker's temperature
 * and travel and holds the signal back. It is the vendor's file and is not used here, so nothing knows when the
 * speaker is in danger, and the amplifier is held to what no sample can make dangerous instead:
 *   - the amplifier's gain is 5 dB at most of its 20, and the volume -12 dB at most of its +12. Against full scale at
 *     20 dB and 0 dB, the loudest Android's driver allows without digital gain, that is 27 dB less: a five-hundredth
 *     of the power. Even an amplifier that made 10 W there makes 20 mW here
 *   - the boost converter stays off, so the output stage never has more than the battery's voltage; and should it ever
 *     be on, its peak current is at its least (1.6 A; the phone's own setting is 4 A)
 *   - the high-pass filter, the DC watchdog and the five measurements the chip's own guards work with stay on
 * These are not settings: every write goes through cs35l43_update(), which works out what the register would hold and
 * refuses anything else (cs35l43_rules). It knows the registers below alone. The chip's one-time memory (0x400 to
 * 0x51c), its keys, its overrides (0x2020, which can tell it to ignore its protection), the release of a tripped
 * protection (0x2034) and its DSP are not among them; a chip that has tripped stays off until its reset.
 *
 * Sources: hakios.cs35l43_regs.h. The order of turning on and off is a fact from the same driver, which writes one more
 * register around it, a test register behind a key (0x2084); that is left out here, and whether the chip needs it shows
 * once there is a clock. Whether the output stage works with the boost off is open too. Written for Scion; no driver's
 * code was taken. Not yet run on a phone.
 */
#ifndef _HAKIOS_CS35L43_H_
#define _HAKIOS_CS35L43_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.cs35l43_regs.h"

#define CS35L43_FRAME           10u
#define CS35L43_READ            0x80000000u
#define CS35L43_SPI_HZ_MAX      4000000u
#define CS35L43_GAIN_MAX_DB     5u              /* the caps: of the amplifier's gain ... */
#define CS35L43_VOLUME_MAX      (-96)           /* ... and of the volume, in eighths of a dB: -12 dB */
#define CS35L43_VOLUME_MIN      (-816)          /* -102 dB */
#define CS35L43_MUTE            (-817)          /* the step below the least volume is silence */
#define CS35L43_PEAK_MAX        CS35L43_PEAK_1600MA
#define CS35L43_LOCK_POLLS      20u             /* of a millisecond, for the PLL */
#define CS35L43_DOWN_POLLS      10u

struct cs35l43 {
	/* n bytes out and in at once with the chip selected; NULL when done, else why not */
	const char *(*xfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n);
	void (*wait_us)(void *ctx, uint32_t us);
	void *ctx;
};

struct cs35l43_state {
	uint32_t id, revision, global, blocks, blocks2, amp, gain, dc_watch, event1, event2, event3;
};

/* the port as the other end drives it: DSP A, both clocks from there */
struct cs35l43_port {
	uint32_t bclk_hz;
	uint8_t slot_bits, sample_bits, slot;   /* the slot this amplifier plays */
};

static inline void
cs35l43_frame(uint8_t tx[CS35L43_FRAME], uint32_t reg, bool write, uint32_t value)
{
	uint32_t address = write ? reg : reg | CS35L43_READ;
	for (unsigned i = 0; i < 4; i++) {
		tx[i] = (uint8_t)(address >> (24 - 8 * i));
		tx[6 + i] = write ? (uint8_t)(value >> (24 - 8 * i)) : 0;
	}
	tx[4] = tx[5] = 0;
}

static inline uint32_t
cs35l43_value(const uint8_t rx[CS35L43_FRAME])
{
	return (uint32_t)rx[6] << 24 | (uint32_t)rx[7] << 16 | (uint32_t)rx[8] << 8 | rx[9];
}

static inline const char *
cs35l43_rd(const struct cs35l43 *c, uint32_t reg, uint32_t *value)
{
	uint8_t tx[CS35L43_FRAME], rx[CS35L43_FRAME] = { 0 };
	cs35l43_frame(tx, reg, false, 0);
	const char *why = c->xfer(c->ctx, tx, rx, sizeof(tx));
	*value = why == NULL ? cs35l43_value(rx) : 0;
	return why;
}

/* a volume in eighths of a dB as AMP_CTRL has it, and back */
static inline uint32_t
cs35l43_volume_bits(int eighths)
{
	return ((uint32_t)eighths << CS35L43_AMP_VOL_SHIFT) & CS35L43_AMP_VOL;
}

static inline int
cs35l43_volume_of(uint32_t amp)
{
	int code = (int)((amp & CS35L43_AMP_VOL) >> CS35L43_AMP_VOL_SHIFT);
	return code >= 0x400 ? code - 0x800 : code;
}

/*
 * The registers this kernel writes: which bits of one it may change, and what the register has to look like after:
 * the bits of `set` all set, those of `clear` all clear, the field `capped` (as it lies) not above `cap`.
 */
struct cs35l43_rule {
	uint32_t reg, may, set, clear, capped, cap;
};

static inline const struct cs35l43_rule *
cs35l43_rule_of(uint32_t reg)
{
	static const struct cs35l43_rule rules[] = {
		{ CS35L43_GLOBAL_EN, 1, 0, 0, 0, 0 },
		{ CS35L43_BLOCK_EN, CS35L43_BLOCK_AMP | CS35L43_BLOCK_BOOST | CS35L43_BLOCK_WATCH, CS35L43_BLOCK_WATCH, CS35L43_BLOCK_BOOST, 0, 0 },
		{ CS35L43_REFCLK, CS35L43_REFCLK_SEL | CS35L43_REFCLK_ON | CS35L43_REFCLK_HZ | CS35L43_REFCLK_OPEN, 0, 0, 0, 0 },
		{ CS35L43_SAMPLE_RATE, CS35L43_RATE_MASK, 0, 0, CS35L43_RATE_MASK, CS35L43_RATE_48K },
		{ CS35L43_FS_MON, 0x00ffffffu, 0, 0, 0, 0 },
		{ CS35L43_BOOST_PEAK, CS35L43_PEAK_MASK, 0, 0, CS35L43_PEAK_MASK, CS35L43_PEAK_MAX },
		{ CS35L43_PORT_EN, CS35L43_PORT_RX | CS35L43_PORT_TX, 0, CS35L43_PORT_TX, 0, 0 },
		{ CS35L43_PORT_FORMAT, CS35L43_PORT_WIDTHS | CS35L43_PORT_KIND | CS35L43_PORT_CLOCKS, 0, CS35L43_PORT_CLOCKS, 0, 0 },
		{ CS35L43_PORT_RX_SLOTS, CS35L43_SLOT_MASK, 0, 0, 0, 0 },
		{ CS35L43_PORT_RX_BITS, CS35L43_BITS_MASK, 0, 0, 0, 0 },
		{ CS35L43_DAC_SOURCE, CS35L43_SOURCE_MASK, 0, 0, CS35L43_SOURCE_MASK, CS35L43_SOURCE_RX1 },
		{ CS35L43_AMP_CTRL, CS35L43_AMP_HPF | CS35L43_AMP_INVERT | CS35L43_AMP_VOL | CS35L43_AMP_RAMP, CS35L43_AMP_HPF, CS35L43_AMP_INVERT, 0, 0 },
		{ CS35L43_AMP_GAIN, CS35L43_GAIN_ZC | CS35L43_GAIN_MASK, 0, 0, CS35L43_GAIN_MASK, CS35L43_GAIN_MAX_DB << CS35L43_GAIN_SHIFT },
		{ CS35L43_ERRATUM, 0xffffffffu, CS35L43_ERRATUM_VALUE, ~CS35L43_ERRATUM_VALUE, 0, 0 },
		{ CS35L43_DC_WATCH, CS35L43_DC_WATCH_ON | CS35L43_DC_WATCH_LEVEL, CS35L43_DC_WATCH_ON, 0, CS35L43_DC_WATCH_LEVEL, CS35L43_DC_WATCH_1 },
	};
	for (unsigned i = 0; i < sizeof(rules) / sizeof(rules[0]); i++) {
		if (rules[i].reg == reg) {
			return &rules[i];
		}
	}
	return NULL;
}

/* whether a register of the list may hold that value: the caps, and the guards on */
static inline bool
cs35l43_may_hold(uint32_t reg, uint32_t value)
{
	const struct cs35l43_rule *r = cs35l43_rule_of(reg);
	if (r == NULL || (value & r->set) != r->set || (value & r->clear) != 0 || (value & r->capped) > r->cap) {
		return false;
	}
	/* the volume has a sign, so its cap is not a mask's */
	return reg != CS35L43_AMP_CTRL ||
	       (cs35l43_volume_of(value) <= CS35L43_VOLUME_MAX && cs35l43_volume_of(value) >= CS35L43_MUTE);
}

/* The one way a register is written: read, the bits of mask changed, refused or written, and read back. */
static inline const char *
cs35l43_update(const struct cs35l43 *c, uint32_t reg, uint32_t mask, uint32_t bits)
{
	uint8_t tx[CS35L43_FRAME], rx[CS35L43_FRAME];
	const struct cs35l43_rule *r = cs35l43_rule_of(reg);
	uint32_t value = 0, got = 0;

	if (r == NULL || (mask & ~r->may) != 0 || (bits & ~mask) != 0) {
		return "not a write this driver makes to the amplifier";
	}
	const char *why = cs35l43_rd(c, reg, &value);
	if (why != NULL) {
		return why;
	}
	value = (value & ~mask) | bits;
	if (!cs35l43_may_hold(reg, value)) {
		return "a value this driver never gives the amplifier";
	}
	cs35l43_frame(tx, reg, true, value);
	if ((why = c->xfer(c->ctx, tx, rx, sizeof(tx))) != NULL || (why = cs35l43_rd(c, reg, &got)) != NULL) {
		return why;
	}
	return (got & mask) == bits ? NULL : "the amplifier did not keep what was written";
}

/* events of the first two registers forgotten, by writing ones to them */
static inline const char *
cs35l43_forget(const struct cs35l43 *c, uint32_t event1, uint32_t event2)
{
	uint8_t tx[CS35L43_FRAME], rx[CS35L43_FRAME];
	cs35l43_frame(tx, CS35L43_EVENT1, true, event1);
	const char *why = c->xfer(c->ctx, tx, rx, sizeof(tx));
	if (why == NULL) {
		cs35l43_frame(tx, CS35L43_EVENT2, true, event2);
		why = c->xfer(c->ctx, tx, rx, sizeof(tx));
	}
	return why;
}

/* what tripped, from the first event register; NULL if nothing did */
static inline const char *
cs35l43_fault(uint32_t event1)
{
	static const struct { uint32_t bit; const char *text; } faults[] = {
		{ CS35L43_EV_AMP_SHORT, "the amplifier found its output shorted" },
		{ CS35L43_EV_TOO_HOT, "the amplifier is too hot and shut its output" },
		{ CS35L43_EV_HOT, "the amplifier warns that it is hot" },
		{ CS35L43_EV_DC, "the amplifier's DC watchdog tripped" },
		{ CS35L43_EV_BOOST_SHORT, "the amplifier's boost converter is shorted" },
		{ CS35L43_EV_BOOST_LOW, "the amplifier's boost voltage is too low" },
		{ CS35L43_EV_BOOST_HIGH, "the amplifier's boost voltage is too high" },
	};
	for (unsigned i = 0; i < sizeof(faults) / sizeof(faults[0]); i++) {
		if (event1 & faults[i].bit) {
			return faults[i].text;
		}
	}
	return NULL;
}

static inline const char *
cs35l43_check(const struct cs35l43 *c)
{
	uint32_t event1 = 0, event2 = 0;
	const char *why = cs35l43_rd(c, CS35L43_EVENT1, &event1);
	if (why == NULL) {
		why = cs35l43_rd(c, CS35L43_EVENT2, &event2);
	}
	if (why == NULL) {
		why = cs35l43_fault(event1);
	}
	if (why == NULL && (event2 & (CS35L43_EV_NO_CLOCK | CS35L43_EV_UNLOCKED)) != 0) {
		why = "the amplifier lost its port's clock";
	}
	return why;
}

/* NULL with the chip known and its state filled in, else why not (what was read stays in s). */
static inline const char *
cs35l43_look(const struct cs35l43 *c, struct cs35l43_state *s)
{
	*s = (struct cs35l43_state){ 0 };
	const struct { uint32_t reg, *to; } reads[] = {
		{ CS35L43_REVID, &s->revision }, { CS35L43_GLOBAL_EN, &s->global }, { CS35L43_BLOCK_EN, &s->blocks },
		{ CS35L43_BLOCK_EN2, &s->blocks2 }, { CS35L43_AMP_CTRL, &s->amp }, { CS35L43_AMP_GAIN, &s->gain },
		{ CS35L43_DC_WATCH, &s->dc_watch }, { CS35L43_EVENT1, &s->event1 }, { CS35L43_EVENT2, &s->event2 },
		{ CS35L43_EVENT3, &s->event3 },
	};
	const char *why = cs35l43_rd(c, CS35L43_DEVID, &s->id);
	if (why != NULL) {
		return why;
	}
	if (s->id == 0 || s->id == 0xffffffffu) {
		return "nothing answers: no supply, held in reset, or the bus does not reach it";
	}
	if (s->id != CS35L43_ID_SHORT && s->id != CS35L43_ID_LONG) {
		return "the chip there does not say it is a CS35L43";
	}
	for (unsigned i = 0; why == NULL && i < sizeof(reads) / sizeof(reads[0]); i++) {
		why = cs35l43_rd(c, reads[i].reg, reads[i].to);
	}
	if (why == NULL && (s->event3 & CS35L43_EV_OTP) != 0) {
		why = "the amplifier's own trim did not load";
	}
	return why;
}

/* the PLL's code for a bit clock, and the port's two windows; false for a clock no port of this kind has */
static inline bool
cs35l43_clock(uint32_t bclk_hz, uint32_t *code, uint32_t *windows)
{
	static const struct { uint32_t hz; uint8_t code, first, second; } clocks[] = {
		{ 1536000, 0x1b, 71, 115 }, { 3072000, 0x21, 36, 60 }, { 6144000, 0x28, 18, 33 },
		{ 12288000, 0x33, 18, 33 }, { 24576000, 0x3b, 18, 33 },
	};
	for (unsigned i = 0; i < sizeof(clocks) / sizeof(clocks[0]); i++) {
		if (clocks[i].hz == bclk_hz) {
			*code = clocks[i].code;
			*windows = (uint32_t)clocks[i].second << 12 | clocks[i].first;
			return true;
		}
	}
	return false;
}

/* the chip off and silent, its caps set, its port as p says. NULL when every register reads back so */
static inline const char *
cs35l43_setup(const struct cs35l43 *c, const struct cs35l43_port *p)
{
	uint32_t code = 0, windows = 0;
	const char *why = NULL;

	if (!cs35l43_clock(p->bclk_hz, &code, &windows) || p->slot_bits == 0 || p->sample_bits == 0 ||
	    p->sample_bits > p->slot_bits || p->slot_bits > 32 || ((uint32_t)p->slot + 1) * p->slot_bits > p->bclk_hz / 48000) {
		return "not a port this driver sets the amplifier up for";
	}
	const struct { uint32_t reg, mask, bits; } steps[] = {
		/* off first; then what holds it back; the erratum; then the clock, with the PLL's loop open meanwhile */
		{ CS35L43_GLOBAL_EN, 1, 0 },
		{ CS35L43_BLOCK_EN, CS35L43_BLOCK_AMP | CS35L43_BLOCK_BOOST | CS35L43_BLOCK_WATCH, CS35L43_BLOCK_WATCH },
		{ CS35L43_AMP_CTRL, CS35L43_AMP_HPF | CS35L43_AMP_INVERT | CS35L43_AMP_VOL, CS35L43_AMP_HPF | cs35l43_volume_bits(CS35L43_MUTE) },
		{ CS35L43_AMP_GAIN, CS35L43_GAIN_ZC | CS35L43_GAIN_MASK, CS35L43_GAIN_ZC | CS35L43_GAIN_MAX_DB << CS35L43_GAIN_SHIFT },
		{ CS35L43_BOOST_PEAK, CS35L43_PEAK_MASK, CS35L43_PEAK_MAX },
		{ CS35L43_DC_WATCH, CS35L43_DC_WATCH_ON | CS35L43_DC_WATCH_LEVEL, CS35L43_DC_WATCH_ON | CS35L43_DC_WATCH_1 },
		{ CS35L43_ERRATUM, 0xffffffffu, CS35L43_ERRATUM_VALUE },
		{ CS35L43_REFCLK, CS35L43_REFCLK_OPEN, CS35L43_REFCLK_OPEN },
		{ CS35L43_REFCLK, CS35L43_REFCLK_HZ, code << CS35L43_REFCLK_HZ_SHIFT },
		{ CS35L43_REFCLK, CS35L43_REFCLK_ON, 0 },
		{ CS35L43_REFCLK, CS35L43_REFCLK_SEL, CS35L43_REFCLK_BCLK },
		{ CS35L43_REFCLK, CS35L43_REFCLK_OPEN, 0 },
		{ CS35L43_REFCLK, CS35L43_REFCLK_ON, CS35L43_REFCLK_ON },
		{ CS35L43_FS_MON, 0x00ffffffu, windows },
		{ CS35L43_SAMPLE_RATE, CS35L43_RATE_MASK, CS35L43_RATE_48K },
		{ CS35L43_PORT_FORMAT, CS35L43_PORT_WIDTHS | CS35L43_PORT_KIND | CS35L43_PORT_CLOCKS, (uint32_t)p->slot_bits << 24 | (uint32_t)p->slot_bits << 16 },
		{ CS35L43_PORT_RX_SLOTS, CS35L43_SLOT_MASK, p->slot },
		{ CS35L43_PORT_RX_BITS, CS35L43_BITS_MASK, p->sample_bits },
		{ CS35L43_DAC_SOURCE, CS35L43_SOURCE_MASK, CS35L43_SOURCE_RX1 },
		{ CS35L43_PORT_EN, CS35L43_PORT_RX | CS35L43_PORT_TX, CS35L43_PORT_RX1 },
	};
	for (unsigned i = 0; why == NULL && i < sizeof(steps) / sizeof(steps[0]); i++) {
		why = cs35l43_update(c, steps[i].reg, steps[i].mask, steps[i].bits);
	}
	return why;
}

/* what holds the amplifier back, read again: a chip that lost its supply for a moment is back at its reset gains */
static inline const char *
cs35l43_held(const struct cs35l43 *c)
{
	static const uint16_t regs[] = { CS35L43_BLOCK_EN, CS35L43_AMP_CTRL, CS35L43_AMP_GAIN, CS35L43_BOOST_PEAK, CS35L43_DC_WATCH, CS35L43_ERRATUM };
	for (unsigned i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
		uint32_t value = 0;
		const char *why = cs35l43_rd(c, regs[i], &value);
		if (why != NULL) {
			return why;
		}
		if (!cs35l43_may_hold(regs[i], value)) {
			return "the amplifier no longer has its limits";
		}
	}
	return NULL;
}

static inline const char *
cs35l43_volume(const struct cs35l43 *c, int eighths)
{
	if (eighths > CS35L43_VOLUME_MAX || eighths < CS35L43_MUTE) {
		return "a value this driver never gives the amplifier";
	}
	return cs35l43_update(c, CS35L43_AMP_CTRL, CS35L43_AMP_VOL, cs35l43_volume_bits(eighths));
}

/* Every step is made whatever became of the one before. NULL when the chip says it has powered down. */
static inline const char *
cs35l43_stop(const struct cs35l43 *c)
{
	uint32_t event1 = 0;
	const char *first = cs35l43_volume(c, CS35L43_MUTE), *why = cs35l43_update(c, CS35L43_BLOCK_EN, CS35L43_BLOCK_AMP, 0);
	first = first != NULL ? first : why;
	why = cs35l43_forget(c, CS35L43_EV_DOWN, 0);
	first = first != NULL ? first : why;
	c->wait_us(c->ctx, 1000);
	why = cs35l43_update(c, CS35L43_GLOBAL_EN, 1, 0);
	first = first != NULL ? first : why;
	for (unsigned i = 0; first == NULL && i < CS35L43_DOWN_POLLS; i++) {
		c->wait_us(c->ctx, 1000);
		first = cs35l43_rd(c, CS35L43_EVENT1, &event1);
		if (event1 & CS35L43_EV_DOWN) {
			return first;
		}
	}
	return first != NULL ? first : "the amplifier did not say it has powered down";
}

/*
 * Turning on, in two halves, after cs35l43_setup(). Each gives NULL, or why not with the chip stopped; if even that failed
 * the chip's reset is the caller's to pull.
 */
static inline const char *
cs35l43_or_stopped(const struct cs35l43 *c, const char *why)
{
	if (why != NULL) {
		(void)cs35l43_stop(c);
	}
	return why;
}

/* the chip on and locked to its port's bit clock, its output stage off */
static inline const char *
cs35l43_ready(const struct cs35l43 *c)
{
	uint32_t event2 = 0;
	const char *why = cs35l43_held(c);
	if (why == NULL) {
		why = cs35l43_volume(c, CS35L43_MUTE);
	}
	if (why == NULL) {
		why = cs35l43_forget(c, CS35L43_EV_FAULTS | CS35L43_EV_DOWN, CS35L43_EV_LOCKED | CS35L43_EV_UNLOCKED | CS35L43_EV_NO_CLOCK);
	}
	if (why == NULL) {
		why = cs35l43_update(c, CS35L43_GLOBAL_EN, 1, 1);
	}
	for (unsigned i = 0; why == NULL && i < CS35L43_LOCK_POLLS && !(event2 & CS35L43_EV_LOCKED); i++) {
		c->wait_us(c->ctx, 1000);
		why = cs35l43_rd(c, CS35L43_EVENT2, &event2);
	}
	if (why == NULL && !(event2 & CS35L43_EV_LOCKED)) {
		why = "no bit clock at the amplifier's port";
	}
	return cs35l43_or_stopped(c, why);
}

/* what is in its slot played, at a volume in eighths of a dB (CS35L43_VOLUME_MIN to _MAX, or CS35L43_MUTE) */
static inline const char *
cs35l43_open(const struct cs35l43 *c, int eighths)
{
	const char *why = eighths > CS35L43_VOLUME_MAX || eighths < CS35L43_MUTE ? "a value this driver never gives the amplifier" :
	    cs35l43_update(c, CS35L43_BLOCK_EN, CS35L43_BLOCK_AMP, CS35L43_BLOCK_AMP);
	if (why == NULL) {
		c->wait_us(c->ctx, 2000);
		why = cs35l43_check(c);
	}
	if (why == NULL) {
		why = cs35l43_volume(c, eighths);
	}
	return cs35l43_or_stopped(c, why);
}

#endif /* _HAKIOS_CS35L43_H_ */
