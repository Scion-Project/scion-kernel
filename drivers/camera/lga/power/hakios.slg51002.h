/* SPDX-License-Identifier: MIT-0 */
/*
 * Renesas' (Dialog's) SLG51002, the power chip of the Pixel 10's cameras: seven of its eight LDOs and two of its
 * switches, each with the one voltage the phone's own device tree gives it. Every write this file makes goes through
 * slg_may_put(): a voltage register takes its LDO's one selector, the enable register never LDO 8 (nothing on this phone
 * is on it), a switch 0 or 1, and no other register is written at all.
 *
 *   slg_open()       the chip known by its pattern number. One revision only, the later one ("AB"): Google's driver
 *                    gives the earlier one other current limits through the chip's test mode, and this file has none
 *   slg_ldo()        an LDO on: the selector inside the limits the chip itself holds, set, read back, then enabled;
 *                    or off
 *   slg_ldo_good()   after its settling time: the output is up and the current limit is not reached
 *   slg_switch()     GPIO 1 or 2 as a power switch
 *
 * Registers are eight bits wide at sixteen-bit addresses, the address's high byte first.
 *
 * Plain C; tools/lga_cam_test.c runs it against a model of the chip (tools/lga-cam-test.sh).
 *
 * Sources, read for the facts, no code taken: Google's GPL-2.0 driver for the chip (soc/gs, slg51002.h, slg51002-core.c,
 * slg51002-regulator.c: the registers, the status bits, the selectors' first value and step, the two revisions' numbers);
 * the phone's stock device tree, Google's factory image CP3A.261005.005, for the voltages. Not yet run on a phone.
 */
#ifndef _HAKIOS_SLG51002_H_
#define _HAKIOS_SLG51002_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SLG_ADDR                0x75
#define SLG_PATTERN             0x1105          /* three bytes, the lowest first */
#define SLG_PATTERN_AB          0xb13103u
#define SLG_PATTERN_AA          0xafda01u
#define SLG_ENABLE              0x110d          /* bit n - 1: LDO n */
#define SLG_FAULT               0x1115
#define SLG_SWITCH(n)           (0x1710 + (n) - 1)
#define SLG_LDOS                7
#define SLG_SWITCHES            2
/* from an LDO's first register, its selector: */
#define SLG_LEAST               0x60
#define SLG_MOST                0x61
#define SLG_STATUS              0xc1
#define SLG_STATUS_LIMIT        0x1             /* at its current limit */
#define SLG_STATUS_UP           0x2             /* the output is good */

struct slg {
	/* one register; NULL when done, else why not */
	const char *(*rd)(void *ctx, uint16_t reg, uint8_t *value);
	const char *(*wr)(void *ctx, uint16_t reg, uint8_t value);
	void *ctx;
};

struct slg_ldo {
	uint16_t base;
	uint16_t first_mv;                      /* selector 0's */
	uint8_t step_mv;
	uint16_t mv;                            /* the one voltage it is ever given */
};

/* LDO n, from 1; NULL for one this driver does not use */
static inline const struct slg_ldo *
slg_ldo_is(unsigned n)
{
	static const struct slg_ldo ldos[SLG_LDOS] = {
		{ 0x2000, 1200, 10, 2900 },     /* the main sensor */
		{ 0x2200, 1200, 10, 2850 },     /* the ultra-wide's analogue */
		{ 0x2300, 1200, 10, 2850 },     /* the telephoto's */
		{ 0x2500, 1200, 10, 2900 },     /* the main's and the telephoto's */
		{ 0x2700, 1200, 10, 3000 },     /* the telephoto's */
		{ 0x2900, 400, 5, 1200 },       /* the ultra-wide's digital */
		{ 0x3100, 400, 5, 1100 },       /* the telephoto's digital */
	};
	return n >= 1 && n <= SLG_LDOS ? &ldos[n - 1] : NULL;
}

static inline uint8_t
slg_selector(const struct slg_ldo *l)
{
	return (uint8_t)((l->mv - l->first_mv) / l->step_mv);
}

/* whether this driver writes that value to that register */
static inline bool
slg_may_put(uint16_t reg, uint8_t value)
{
	if (reg == SLG_ENABLE) {
		return (value >> SLG_LDOS) == 0;
	}
	if (reg == SLG_SWITCH(1) || reg == SLG_SWITCH(2)) {
		return value <= 1;
	}
	for (unsigned n = 1; n <= SLG_LDOS; n++) {
		if (reg == slg_ldo_is(n)->base) {
			return value == slg_selector(slg_ldo_is(n));
		}
	}
	return false;
}

/* a register written, and read back */
static inline const char *
slg_put(const struct slg *s, uint16_t reg, uint8_t value)
{
	uint8_t is = 0;
	const char *why;
	if (!slg_may_put(reg, value)) {
		return "not a write this driver makes to the cameras' power chip";
	}
	why = s->wr(s->ctx, reg, value);
	if (why == NULL) {
		why = s->rd(s->ctx, reg, &is);
	}
	return why != NULL ? why : is == value ? NULL : "the cameras' power chip did not take a register";
}

/* NULL with the chip known; *pattern as read whenever it was. Nothing is written */
static inline const char *
slg_open(const struct slg *s, uint32_t *pattern)
{
	*pattern = 0;
	for (unsigned i = 0; i < 3; i++) {
		uint8_t v = 0;
		const char *why = s->rd(s->ctx, (uint16_t)(SLG_PATTERN + i), &v);
		if (why != NULL) {
			return why;
		}
		*pattern |= (uint32_t)v << (8 * i);
	}
	if (*pattern == SLG_PATTERN_AA) {
		return "the cameras' power chip is the early revision, which needs settings this driver does not have";
	}
	return *pattern == SLG_PATTERN_AB ? NULL : "the chip at the cameras' power chip's address is not the one expected";
}

static inline const char *
slg_ldo(const struct slg *s, unsigned n, bool on)
{
	const struct slg_ldo *l = slg_ldo_is(n);
	uint8_t enabled = 0, least = 0, most = 0, is = 0;
	const char *why;
	if (l == NULL) {
		return "not one of the cameras' LDOs";
	}
	if ((why = s->rd(s->ctx, SLG_ENABLE, &enabled)) != NULL) {
		return why;
	}
	const uint8_t bit = (uint8_t)(1u << (n - 1)), want = slg_selector(l);
	if (!on) {
		return (enabled & bit) == 0 ? NULL : slg_put(s, SLG_ENABLE, enabled & (uint8_t)~bit);
	}
	if ((why = s->rd(s->ctx, l->base + SLG_LEAST, &least)) != NULL || (why = s->rd(s->ctx, l->base + SLG_MOST, &most)) != NULL ||
	    (why = s->rd(s->ctx, l->base, &is)) != NULL) {
		return why;
	}
	if (want < least || want > most) {
		return "the camera's voltage is outside the limits its power chip holds";
	}
	if (is != want) {
		if ((enabled & bit) != 0) {
			return "a camera supply is on at another voltage: left alone";
		}
		if ((why = slg_put(s, l->base, want)) != NULL) {
			return why;
		}
	}
	return (enabled & bit) != 0 ? NULL : slg_put(s, SLG_ENABLE, enabled | bit);
}

static inline const char *
slg_ldo_good(const struct slg *s, unsigned n)
{
	const struct slg_ldo *l = slg_ldo_is(n);
	uint8_t status = 0;
	const char *why = l == NULL ? "not one of the cameras' LDOs" : s->rd(s->ctx, l->base + SLG_STATUS, &status);
	if (why != NULL) {
		return why;
	}
	if ((status & SLG_STATUS_LIMIT) != 0) {
		return "a camera supply is at its current limit";
	}
	return (status & SLG_STATUS_UP) != 0 ? NULL : "a camera supply did not come up";
}

static inline const char *
slg_switch(const struct slg *s, unsigned n, bool on)
{
	if (n < 1 || n > SLG_SWITCHES) {
		return "not one of the cameras' switches";
	}
	return slg_put(s, (uint16_t)SLG_SWITCH(n), on);
}

#endif /* _HAKIOS_SLG51002_H_ */
