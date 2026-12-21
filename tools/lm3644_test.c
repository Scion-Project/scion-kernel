// SPDX-License-Identifier: MIT-0
/*
 * drivers/camera/flash/hakios.lm3644.h on a computer (tools/lm3644-test.sh, under the sanitizers): a model of the
 * LM3644's registers that works out, after every write, what current each LED carries and in which mode, and keeps
 * the most it ever saw. The checks restate the data sheet's numbers instead of taking them from the header.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.lm3644.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
is(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

static struct chip {
	uint8_t reg[16];
	bool tt, there;
	uint8_t fault1, fault2;         /* raised when torch mode is entered */
	int fail_at;                    /* the n-th access from now fails (1: the next); 0: none */
	bool drop_mode;                 /* the chip does not keep torch mode */
	/* seen */
	unsigned writes, other_writes, accesses;
	uint32_t ua_max[2], ua_now[2];
	bool flash, ir, pins, follow_lit;
	char log[512];
} C;

static void
chip_new(bool tt)
{
	memset(&C, 0, sizeof(C));
	C.there = true;
	C.tt = tt;
	C.reg[0x01] = 0x80; C.reg[0x02] = 0x01; C.reg[0x03] = 0xbf; C.reg[0x04] = 0x3f; C.reg[0x05] = 0xbf; C.reg[0x06] = 0x3f;
	C.reg[0x07] = 0x09; C.reg[0x08] = 0x1a; C.reg[0x09] = 0x08;
	C.reg[0x0c] = tt ? 0x04 : 0x02;
}

/* what the LEDs carry now, by the data sheet: 0.977 mA + 1.4 mA a step, twice that on the TT */
static void
chip_settle(void)
{
	uint8_t en = C.reg[0x01], mode = (en >> 2) & 3;
	uint32_t code1 = C.reg[0x05] & 0x7f, code2 = (C.reg[0x05] & 0x80) ? code1 : (uint32_t)(C.reg[0x06] & 0x7f);
	uint32_t unit = C.tt ? 2 : 1;
	C.ua_now[0] = (mode == 2 && (en & 1)) ? (code1 * 1400 + 977) * unit : 0;
	C.ua_now[1] = (mode == 2 && (en & 2)) ? (code2 * 1400 + 977) * unit : 0;
	for (int i = 0; i < 2; i++) {
		if (C.ua_now[i] > C.ua_max[i]) {
			C.ua_max[i] = C.ua_now[i];
		}
	}
	C.flash = C.flash || mode == 3;
	C.ir = C.ir || mode == 1;
	C.pins = C.pins || (en & 0x30) != 0;
	C.follow_lit = C.follow_lit || (mode == 2 && (en & 2) && (C.reg[0x05] & 0x80));
}

static const char *
chip_access(void)
{
	C.accesses++;
	if (!C.there) {
		return "no device answered at the address";
	}
	if (C.fail_at != 0 && --C.fail_at == 0) {
		return "the device refused a byte";
	}
	return NULL;
}

static const char *
chip_rd(void *ctx, uint8_t reg, uint8_t *value)
{
	(void)ctx;
	const char *why = chip_access();
	if (why != NULL) {
		return why;
	}
	*value = reg < 16 ? C.reg[reg] : 0;
	if (reg == 0x0a || reg == 0x0b) {
		C.reg[reg] = 0;                 /* read clears */
	}
	return NULL;
}

static const char *
chip_wr(void *ctx, uint8_t reg, uint8_t value)
{
	(void)ctx;
	const char *why = chip_access();
	size_t n = strlen(C.log);
	if (why != NULL) {
		return why;
	}
	C.writes++;
	snprintf(C.log + n, sizeof(C.log) - n, "%02x=%02x ", reg, value);
	if (reg != 0x01 && reg != 0x05 && reg != 0x06) {
		C.other_writes++;
	}
	if (reg < 16) {
		C.reg[reg] = value;
	}
	chip_settle();
	if (reg == 0x01 && (value & 0x0c) == 0x08) {
		if (C.fault1 || C.fault2) {
			C.reg[0x0a] |= C.fault1;
			C.reg[0x0b] |= C.fault2;
			C.reg[0x01] &= (uint8_t)~0x0c;  /* a fault: standby until the flags are read */
		} else if (C.drop_mode) {
			C.reg[0x01] &= (uint8_t)~0x0c;
		}
		chip_settle();
	}
	return NULL;
}

static const struct lm3644 L = { chip_rd, chip_wr, NULL };

/* nothing this driver must never do was done, and no LED carried more than 100 mA */
static void
tame(const char *what)
{
	CHECK(!C.flash && !C.ir && !C.pins && !C.follow_lit && C.other_writes == 0, what);
	CHECK(C.ua_max[0] <= 100000 && C.ua_max[1] <= 100000, what);
}

static void
currents(void)
{
	CHECK(lm3644_ua(false, 0) == 977 && lm3644_ua(false, 8) == 12177 && lm3644_ua(false, 0x7f) == 178777, "the LM3644's steps");
	CHECK(lm3644_ua(true, 0) == 1954 && lm3644_ua(true, 8) == 24354 && lm3644_ua(true, 0x7f) == 357554, "the TT's: twice");
	CHECK(lm3644_ua(false, 0x88) == 12177, "the follow bit is not part of the code");
	CHECK(lm3644_code(false, 12177) == 8 && lm3644_code(false, 12176) == 7 && lm3644_code(false, 13576) == 8, "the code not above a current");
	CHECK(lm3644_code(true, 24354) == 8 && lm3644_code(true, 24353) == 7, "on the TT");
	CHECK(lm3644_code(false, 976) == -1 && lm3644_code(false, 977) == 0 && lm3644_code(true, 1953) == -1 && lm3644_code(false, 0) == -1,
	    "less than the least step: none");
	CHECK(lm3644_code(false, 100000) == 70 && lm3644_code(false, 500000) == 70, "never above 100 mA: code 70 is 98.977 mA");
	CHECK(lm3644_code(true, 100000) == 35 && lm3644_code(true, 4000000000u) == 35, "on the TT code 35 is 99.954 mA");
	for (uint32_t ua = 0; ua <= 200000; ua += 331) {
		for (int tt = 0; tt < 2; tt++) {
			int c = lm3644_code(tt, ua);
			uint32_t unit = tt ? 2 : 1, cap = ua > 100000 ? 100000 : ua;
			CHECK(c == -1 ? cap < 977 * unit : ((uint32_t)c * 1400 + 977) * unit <= cap && ((uint32_t)(c + 1) * 1400 + 977) * unit > cap,
			    "the highest code not above the current, at every current");
		}
	}
}

static void
writes(void)
{
	/* every value of every register: what goes through is three registers, standby and torch mode, to 100 mA */
	for (int tt = 0; tt < 2; tt++) {
		for (unsigned reg = 0; reg < 256; reg++) {
			for (unsigned v = 0; v < 256; v++) {
				bool may = lm3644_may_put(tt, (uint8_t)reg, (uint8_t)v), want;
				if (reg == 0x01) {
					want = v == 0x80 || v == 0x89 || v == 0x8a || v == 0x8b;
				} else if (reg == 0x05 || reg == 0x06) {
					want = v < 0x80 && (v * 1400 + 977) * (tt ? 2u : 1u) <= 100000;
				} else {
					want = false;
				}
				CHECK(may == want, "the writes this driver makes, and no other");
			}
		}
	}
	chip_new(false);
	CHECK(is(lm3644_put(&L, false, 0x01, 0x8f), "not a write this driver makes to the flash chip"), "flash mode refused");
	CHECK(is(lm3644_put(&L, false, 0x01, 0x85), "not a write this driver makes to the flash chip"), "IR mode refused");
	CHECK(is(lm3644_put(&L, false, 0x07, 0x89), "not a write this driver makes to the flash chip"), "the software reset refused");
	CHECK(is(lm3644_put(&L, false, 0x05, 0x47), "not a write this driver makes to the flash chip"), "100.377 mA refused");
	CHECK(is(lm3644_put(&L, true, 0x06, 0x24), "not a write this driver makes to the flash chip"), "on the TT 102.754 mA refused");
	CHECK(C.accesses == 0, "none of them reached the chip");
	CHECK(lm3644_put(&L, false, 0x05, 0x46) == NULL && lm3644_put(&L, true, 0x06, 0x23) == NULL && C.writes == 2, "the last ones below it go");
}

static void
looking(void)
{
	struct lm3644_state s;
	chip_new(false);
	C.reg[0x0a] = 0x02; C.reg[0x0b] = 0x04;
	memset(&s, 0xee, sizeof(s));
	CHECK(lm3644_look(&L, &s) == NULL, "the chip is found");
	CHECK(s.device == 0x02 && !s.tt && s.enable == 0x80 && s.torch1 == 0xbf && s.torch2 == 0x3f && s.flags1 == 0x02 && s.flags2 == 0x04,
	    "as it stands after reset, with the flags it had");
	CHECK(C.writes == 0 && C.reg[0x0a] == 0 && C.reg[0x0b] == 0, "nothing written; the flags read, which clears them");
	chip_new(true);
	CHECK(lm3644_look(&L, &s) == NULL && s.tt && s.device == 0x04, "the TT");
	chip_new(false);
	C.reg[0x0c] = 0x03;
	CHECK(is(lm3644_look(&L, &s), "the chip at the flash's address is not an LM3644") && C.accesses == 1, "another chip: one read, no more");
	C.reg[0x0c] = 0x00;
	CHECK(is(lm3644_look(&L, &s), "the chip at the flash's address is not an LM3644"), "a chip that says nothing of itself");
	chip_new(false);
	C.there = false;
	CHECK(is(lm3644_look(&L, &s), "no device answered at the address"), "no chip");
	for (int n = 1; n <= 6; n++) {
		chip_new(false);
		C.fail_at = n;
		CHECK(is(lm3644_look(&L, &s), "the device refused a byte") && C.accesses == (unsigned)n && C.writes == 0, "a read that fails stops the look");
	}
}

static void
lighting(void)
{
	struct lm3644_state s;
	for (int tt = 0; tt < 2; tt++) {
		chip_new(tt);
		CHECK(lm3644_look(&L, &s) == NULL, "found");
		CHECK(lm3644_light(&L, &s, LM3644_EN_LED1, 8) == NULL, "LED1 lit");
		CHECK(strcmp(C.log, "01=80 05=08 06=08 01=89 ") == 0, "standby, both currents, torch mode with LED1");
		CHECK(C.ua_now[0] == (tt ? 24354u : 12177u) && C.ua_now[1] == 0, "LED1 at code 8, LED2 out");
		CHECK(lm3644_dark(&L) == NULL && C.ua_now[0] == 0 && C.ua_now[1] == 0 && C.reg[0x01] == 0x80, "out again");
		tame("after LED1");

		chip_new(tt);
		CHECK(lm3644_look(&L, &s) == NULL && lm3644_light(&L, &s, LM3644_EN_LED2, 8) == NULL, "LED2 lit");
		CHECK(C.ua_now[0] == 0 && C.ua_now[1] == (tt ? 24354u : 12177u) && C.reg[0x01] == 0x8a, "LED2 at code 8, not at the reset code of LED1");
		tame("after LED2");

		chip_new(tt);
		int top = lm3644_code(tt, 50000);
		CHECK(lm3644_look(&L, &s) == NULL && lm3644_light(&L, &s, LM3644_LEDS, (uint8_t)top) == NULL, "both lit at 50 mA each");
		CHECK(C.ua_now[0] == C.ua_now[1] && C.ua_now[0] <= 50000 && C.ua_now[0] > 47000 && C.reg[0x01] == 0x8b, "both at the code");
		/* a lower level while lit: through standby, never the new current on top of the old mode for a moment */
		CHECK(lm3644_light(&L, &s, LM3644_EN_LED1, 0) == NULL && C.ua_now[0] == (tt ? 1954u : 977u) && C.ua_now[1] == 0, "then LED1 alone at the least");
		tame("after both");
	}
	chip_new(false);
	CHECK(lm3644_look(&L, &s) == NULL, "found");
	CHECK(is(lm3644_light(&L, &s, 0, 8), "no such LED of the flash chip") && is(lm3644_light(&L, &s, 4, 8), "no such LED of the flash chip") &&
	    is(lm3644_light(&L, &s, 0x0b, 8), "no such LED of the flash chip") && C.writes == 0, "no LED, or bits that are not LEDs: nothing written");
	CHECK(is(lm3644_light(&L, &s, LM3644_LEDS, 0x47), "not a write this driver makes to the flash chip") && C.ua_max[0] == 0, "above 100 mA: not lit");
	CHECK(is(lm3644_light(&L, &s, LM3644_LEDS, 0x88), "not a write this driver makes to the flash chip") && C.ua_max[0] == 0, "the follow bit: not lit");
	s.tt = true;            /* the caller's word for the chip decides the cap */
	CHECK(is(lm3644_light(&L, &s, LM3644_LEDS, 0x24), "not a write this driver makes to the flash chip"), "the TT's cap on a TT");
	tame("after refusals");

	/* faults */
	static const struct { uint8_t f1, f2; } faults[] = { { 0x02, 0 }, { 0x04, 0 }, { 0x10, 0 }, { 0x20, 0 }, { 0x40, 0 }, { 0, 0x01 }, { 0, 0x02 } };
	for (unsigned i = 0; i < sizeof(faults) / sizeof(faults[0]); i++) {
		chip_new(false);
		CHECK(lm3644_look(&L, &s) == NULL, "found");
		C.fault1 = faults[i].f1; C.fault2 = faults[i].f2;
		const char *why = lm3644_light(&L, &s, LM3644_LEDS, 8);
		CHECK(why != NULL && C.reg[0x01] == 0x80 && C.ua_now[0] == 0 && C.ua_now[1] == 0, "a fault: not lit, standby");
	}
	/* each fault seen only in the flags: the chip still says torch mode */
	for (unsigned i = 0; i < sizeof(faults) / sizeof(faults[0]); i++) {
		chip_new(false);
		CHECK(lm3644_look(&L, &s) == NULL && lm3644_light(&L, &s, LM3644_LEDS, 8) == NULL, "lit");
		C.reg[0x0a] = faults[i].f1; C.reg[0x0b] = faults[i].f2;
		CHECK(is(lm3644_light(&L, &s, LM3644_LEDS, 8), "the flash chip reports a fault") && C.reg[0x01] == 0x80, "a fault in the flags alone: standby");
	}
	chip_new(false);
	CHECK(lm3644_look(&L, &s) == NULL, "found");
	C.reg[0x0a] = 0x89; C.reg[0x0b] = 0x04;      /* TX, current limit, flash time-out, the input monitor: not faults of the torch */
	CHECK(lm3644_light(&L, &s, LM3644_LEDS, 8) == NULL && C.ua_now[0] == 12177, "flags that are not faults do not put it out");
	chip_new(false);
	CHECK(lm3644_look(&L, &s) == NULL, "found");
	C.drop_mode = true;
	CHECK(is(lm3644_light(&L, &s, LM3644_LEDS, 8), "the flash chip did not keep torch mode") && C.reg[0x01] == 0x80, "torch mode not kept");

	/* any access failing: never left lit by this code's own doing */
	for (int n = 1; n <= 7; n++) {
		chip_new(false);
		CHECK(lm3644_look(&L, &s) == NULL, "found");
		C.fail_at = n;
		const char *why = lm3644_light(&L, &s, LM3644_LEDS, 8);
		CHECK(is(why, "the device refused a byte"), "an access that fails fails the lighting");
		CHECK(C.reg[0x01] == 0x80 && C.ua_now[0] == 0, "and the chip is in standby after");
		tame("after a failed access");
	}
}

int
main(void)
{
	currents();
	writes();
	looking();
	lighting();
	printf("lm3644-test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
