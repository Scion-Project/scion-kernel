// SPDX-License-Identifier: MIT-0
/*
 * drivers/power/max77779/hakios.max77779_fg.h on a computer (tools/max77779-test.sh, under the sanitizers): a gauge
 * and a charger that are two tables of registers, read through the accessors the header is given. The numbers a
 * register stands for are worked out here by hand from the chip's units, not with the header's own arithmetic.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.max77779_fg.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
is(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

static struct chip {
	uint16_t fg[256];
	uint8_t chg[256];
	int fail_fg, fail_chg;          /* the register whose read fails; -1: none */
	unsigned reads;
} c;

static const char *
gauge16(void *ctx, uint8_t reg, uint16_t *v)
{
	struct chip *x = ctx;
	x->reads++;
	if (reg == x->fail_fg) {
		return "the bus failed";
	}
	*v = x->fg[reg];
	return NULL;
}

static const char *
charger8(void *ctx, uint8_t reg, uint8_t *v)
{
	struct chip *x = ctx;
	x->reads++;
	if (reg == x->fail_chg) {
		return "the charger's bus failed";
	}
	*v = x->chg[reg];
	return NULL;
}

static const struct max77779_io io = { gauge16, charger8, &c, 200 };

/* a Pixel 10 at rest on its charger: 4.2 V, 57.5 %, 28.5 C, taking 1 A, 2857.5 of 4970 mAh, 51 cycles */
static void
at_rest(void)
{
	memset(&c, 0, sizeof(c));
	c.fail_fg = c.fail_chg = -1;
	c.fg[0x21] = 0x6200;
	c.fg[0x00] = 0x0080;            /* bits that are not "no battery" */
	c.fg[0x07] = 0x3980;            /* 57.5 * 256 */
	c.fg[0x1a] = 53760;             /* 4.2 V / 78.125 uV */
	c.fg[0x1c] = 1280;              /* 1 A / 781.25 uA */
	c.fg[0x1b] = 0x1c80;            /* 28.5 * 256 */
	c.fg[0x06] = 1143;              /* 2857.5 mAh / 2.5 */
	c.fg[0x10] = 1960;              /* 4900 mAh */
	c.fg[0x18] = 1988;              /* 4970 mAh */
	c.fg[0x17] = 207;               /* 51.75 cycles */
	c.chg[0xb6] = 0x40 | 0x1f;      /* the USB input good */
	c.chg[0xb8] = 0x31;             /* constant current; the high bits are the battery's own details */
}

static void
readings(void)
{
	struct max77779_reading r;
	at_rest();
	memset(&r, 0xee, sizeof(r));
	CHECK(max77779_read(&io, &r) == NULL, "a gauge at rest is read");
	CHECK(r.voltage_uv == 4200000, "4.2 V");
	CHECK(r.percent_hundredths == 5750, "57.5 %");
	CHECK(r.temperature_hundredths == 2850, "28.5 C");
	CHECK(r.current_ua == 1000000, "1 A into the battery");
	CHECK(r.charge_uah == 2857500 && r.full_uah == 4900000 && r.design_uah == 4970000, "its three capacities");
	CHECK(r.cycles == 51, "51 whole cycles");
	CHECK(r.present && r.external && !r.wireless && r.status == MAX77779_CHARGING, "there, on a cable, charging");

	c.fg[0x1c] = (uint16_t)-2560;
	c.fg[0x1b] = (uint16_t)-0x0a40;                 /* -10.25 C */
	c.chg[0xb6] = 0x1f;
	c.chg[0xb8] = 0x08;
	CHECK(max77779_read(&io, &r) == NULL && r.current_ua == -2000000, "2 A out of the battery is negative");
	CHECK(r.temperature_hundredths == -1025, "a temperature under zero");
	CHECK(!r.external && r.status == MAX77779_DISCHARGING, "no cable: discharging");

	c.chg[0xb6] = 0x20;
	c.chg[0xb8] = 0x02;
	CHECK(max77779_read(&io, &r) == NULL && r.external && r.wireless && r.status == MAX77779_CHARGING, "on a wireless charger");
	c.chg[0xb6] = 0x40;
	c.chg[0xb8] = 0x04;
	CHECK(max77779_read(&io, &r) == NULL && r.status == MAX77779_FULL, "done, on a cable: full");
	c.chg[0xb8] = 0x03;
	CHECK(max77779_read(&io, &r) == NULL && r.status == MAX77779_CHARGING, "top-off is still charging");
	c.chg[0xb8] = 0x00;
	CHECK(max77779_read(&io, &r) == NULL && r.status == MAX77779_CHARGING, "a dead battery's trickle is charging");
	for (unsigned d = 5; d < 16; d++) {
		c.chg[0xb8] = (uint8_t)(0x70 | d);
		c.chg[0xb6] = 0x40;
		CHECK(max77779_read(&io, &r) == NULL && r.status == MAX77779_NOT_CHARGING, "the charger off on a cable: not charging");
		c.chg[0xb6] = 0;
		CHECK(max77779_read(&io, &r) == NULL && r.status == MAX77779_DISCHARGING, "and off it: discharging");
	}
	c.chg[0xb8] = 0x04;
	CHECK(max77779_read(&io, &r) == NULL && r.status == MAX77779_DISCHARGING, "done with the cable gone is not full");

	at_rest();
	c.fg[0x00] |= 0x0008;
	CHECK(max77779_read(&io, &r) == NULL && !r.present, "the gauge's no-battery bit");
	c.fg[0x00] = 0xfff7;
	CHECK(max77779_read(&io, &r) == NULL && r.present, "and no other bit of the status");
	c.fg[0x07] = 0x6500;
	CHECK(max77779_read(&io, &r) == NULL && r.percent_hundredths == 10000, "more than 100 % is 100 %");
	c.fg[0x07] = 0xffff;
	CHECK(max77779_read(&io, &r) == NULL && r.percent_hundredths == 10000, "the largest state of charge too");
	c.fg[0x07] = 0x00ff;
	CHECK(max77779_read(&io, &r) == NULL && r.percent_hundredths == 99, "255/256 of a percent is not yet one");
	c.fg[0x06] = c.fg[0x10] = c.fg[0x18] = 0xffff;
	c.fg[0x17] = 0xffff;
	CHECK(max77779_read(&io, &r) == NULL && r.charge_uah == 163837500 && r.cycles == 16383, "the largest capacity and count, unharmed");
	c.fg[0x1c] = 0x8000;
	CHECK(max77779_read(&io, &r) == NULL && r.current_ua == -25600000, "the largest current out");

	/* another resistor */
	at_rest();
	struct max77779_io five = io;
	five.rsense = 500;
	CHECK(max77779_read(&five, &r) == NULL && r.current_ua == 400000 && r.charge_uah == 1143000, "5 milli-ohms: 312.5 uA and 1 mAh a count");
}

static void
refusals(void)
{
	static const uint8_t fg_regs[] = { 0x21, 0x00, 0x07, 0x1a, 0x1c, 0x1b, 0x06, 0x10, 0x18, 0x17 };
	struct max77779_reading r, was;
	at_rest();
	CHECK(max77779_read(&io, &was) == NULL, "a reading to compare with");
	r = was;

	for (unsigned i = 0; i < sizeof(fg_regs); i++) {
		at_rest();
		c.fg[0x07] = 0x1000;                    /* what a reading would change */
		c.fail_fg = fg_regs[i];
		CHECK(is(max77779_read(&io, &r), "the bus failed") && r.percent_hundredths == was.percent_hundredths,
		    "a gauge register that cannot be read: the bus's reason, and the reading as it was");
	}
	for (unsigned reg = 0xb6; reg <= 0xb8; reg += 2) {
		at_rest();
		c.fg[0x07] = 0x1000;
		c.fail_chg = (int)reg;
		CHECK(is(max77779_read(&io, &r), "the charger's bus failed") && r.percent_hundredths == was.percent_hundredths,
		    "a charger register that cannot be read: the same");
	}

	at_rest();
	c.fg[0x21] = 0x6300;
	CHECK(max77779_read(&io, &r) == NULL, "the gauge's second name");
	c.fg[0x21] = 0x51ff;
	CHECK(max77779_read(&io, &r) == NULL, "and its third, whatever the low byte");
	static const uint16_t others[] = { 0x0000, 0xffff, 0x0062, 0x6400, 0x6100, 0x5000, 0x5200, 0x4062 };
	for (unsigned i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
		c.fg[0x21] = others[i];
		c.reads = 0;
		CHECK(is(max77779_read(&io, &r), "what answers is not a MAX77779 gauge"), "another chip's name is refused");
		CHECK(c.reads == 1, "before anything else of it is read");
	}

	at_rest();
	c.fg[0x1a] = 25600;                             /* 2.0 V */
	CHECK(max77779_read(&io, &r) == NULL && r.voltage_uv == 2000000, "2.0 V is a battery's, just");
	c.fg[0x1a] = 25599;
	CHECK(is(max77779_read(&io, &r), "the gauge's voltage is no battery's"), "a count under 2.0 V is not");
	c.fg[0x1a] = 64000;                             /* 5.0 V */
	CHECK(max77779_read(&io, &r) == NULL && r.voltage_uv == 5000000, "5.0 V is, just");
	c.fg[0x1a] = 64001;
	CHECK(is(max77779_read(&io, &r), "the gauge's voltage is no battery's"), "a count over is not");
	c.fg[0x1a] = 0;
	CHECK(is(max77779_read(&io, &r), "the gauge's voltage is no battery's"), "a gauge that reads zero is refused");
	c.fg[0x1a] = 0xffff;
	r = was;
	CHECK(is(max77779_read(&io, &r), "the gauge's voltage is no battery's") && memcmp(&r, &was, sizeof(r)) == 0,
	    "a bus that reads all ones is refused, the reading untouched");

	at_rest();
	struct max77779_io none = io;
	none.rsense = 0;
	c.reads = 0;
	CHECK(is(max77779_read(&none, &r), "the gauge has no sense resistor to count by") && c.reads == 0, "no resistor: refused, nothing read");
}

int
main(void)
{
	readings();
	refusals();
	printf("max77779_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
