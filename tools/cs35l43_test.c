// SPDX-License-Identifier: MIT-0
/*
 * drivers/audio/codec/cs35l43/hakios.cs35l43.h on a computer (tools/cs35l43-test.sh, under the sanitizers): a model of the
 * amplifier behind its ten-byte messages. After every message the model works out how loud the chip could be, and
 * keeps the most it ever saw, together with every write to a register nobody may touch, and everything done in the
 * wrong order. The checks restate the registers and the caps as numbers instead of taking them from the headers.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.cs35l43.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
is(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

#define REGS 0x4100u                    /* the model's registers: 0 to 0x103fc */
static struct chip {
	uint32_t reg[REGS];
	bool dead;                      /* nobody drives the line */
	uint32_t bclk;                  /* the clock at the port, 0 none */
	uint32_t trip;                  /* events of the first register raised once the output stage is on */
	bool lose_clock, never_down;
	uint32_t stuck;                 /* this register keeps what it has */
	int fail_at;                    /* the n-th message from now fails (1: the next) */
	/* seen */
	unsigned messages, writes;
	bool bad_frame, bad_write, loud, boosted, bare, unlocked_on, on_unmuted, pll_order, global_first, setup_on;
	bool talks, masters, off_with_amp;
	uint32_t waited, waited_since_write;
	int top_eighths;                /* the loudest while the output stage was on: volume + gain, in eighths of a dB */
} C;

static uint32_t *
at(uint32_t reg)
{
	return &C.reg[reg / 4];
}

static int
volume_of(uint32_t amp)
{
	int v = (int)((amp >> 3) & 0x7ff);
	return v > 1023 ? v - 2048 : v;
}

static void
chip_new(void)
{
	memset(&C, 0, sizeof(C));
	*at(0x0000) = 0x35a43;
	*at(0x0004) = 0xa0;
	*at(0x2014) = 0;
	*at(0x2018) = 0x3721;           /* as loud and as open as a chip might come out of its reset */
	*at(0x201c) = 0x01000011;
	*at(0x2c04) = 0x0010;
	*at(0x2c0c) = 3;
	*at(0x3808) = 0x4a;
	*at(0x4800) = 0x00010001;
	*at(0x4808) = 0x20200211;
	*at(0x4820) = 0x01010100;
	*at(0x4840) = 0x18;
	*at(0x6000) = 0x00004002;
	*at(0x6c04) = 0x00000273;
	*at(0x7424) = 0x00000006;
	*at(0x10010) = 0x08000000;      /* an old event */
	C.top_eighths = -100000;
}

static uint32_t
pll_hz(void)
{
	switch ((*at(0x2c04) >> 5) & 0x3f) {
	case 0x1b: return 1536000;
	case 0x21: return 3072000;
	case 0x28: return 6144000;
	case 0x33: return 12288000;
	case 0x3b: return 24576000;
	default: return 1;
	}
}

static void
chip_settle(void)
{
	uint32_t blocks = *at(0x2018), amp = *at(0x6000);
	bool on = *at(0x2014) & 1, stage = on && (blocks & 1);
	if (on && C.bclk != 0 && pll_hz() == C.bclk && (*at(0x2c04) & 0x817) == 0x10) {
		*at(0x10014) |= 1;
	}
	if (on && (blocks & 0x30)) {
		C.boosted = true;
	}
	if (stage) {
		int now = volume_of(amp) + (int)((*at(0x6c04) >> 5) & 0x1f) * 8;
		C.top_eighths = now > C.top_eighths ? now : C.top_eighths;
		/* no more than -12 dB, 5 dB, and 1.6 A should the boost be on */
		C.loud = C.loud || volume_of(amp) > -96 || ((*at(0x6c04) >> 5) & 0x1f) > 5 || (*at(0x3808) & 0x7f) > 0x10;
		C.bare = C.bare || (blocks & 0x3700) != 0x3700 || !(amp & 0x8000) || (amp & 0x4000) || (*at(0x7424) & 0x7f) != 3 ||
		    *at(0x7404) != 0x11330000;
		C.unlocked_on = C.unlocked_on || !(*at(0x10014) & 1);
		*at(0x10010) |= C.trip;
		if (C.lose_clock) {
			*at(0x10014) |= 0x100;
		}
	}
	C.talks = C.talks || (on && (*at(0x4800) & 0xf));
	C.masters = C.masters || (on && (*at(0x4808) & 0x77));
}

static bool
writable(uint32_t reg)
{
	static const uint32_t list[] = { 0x2014, 0x2018, 0x2c04, 0x2c0c, 0x2d10, 0x3808, 0x4800, 0x4808, 0x4820, 0x4840, 0x4c00, 0x6000,
	    0x6c04, 0x7404, 0x7424, 0x10010, 0x10014 };
	for (unsigned i = 0; i < sizeof(list) / sizeof(list[0]); i++) {
		if (list[i] == reg) {
			return true;
		}
	}
	return false;
}

static void
chip_write(uint32_t reg, uint32_t value)
{
	uint32_t was = *at(reg), stage = *at(0x2018) & 1, on = *at(0x2014) & 1;
	C.writes++;
	C.bad_write = C.bad_write || !writable(reg);
	if (reg == 0x10010 || reg == 0x10014) {
		*at(reg) &= ~value;
		return;
	}
	if (C.writes == 1) {
		C.global_first = reg == 0x2014 && !(value & 1);
	}
	if (reg != 0x2014 && reg != 0x2018 && reg != 0x6000 && on) {
		C.setup_on = true;
	}
	/* the PLL's source and code change only with its loop open and its clock off or the loop open */
	if (reg == 0x2c04 && ((was ^ value) & 0x7e7) && !(was & 0x800)) {
		C.pll_order = true;
	}
	if (reg == 0x2c04 && ((was ^ value) & 7) && (was & 0x10)) {
		C.pll_order = true;
	}
	/* the output stage comes on in silence; the chip goes off with it already off, a millisecond later */
	if (reg == 0x2018 && (value & 1) && !stage && on && volume_of(*at(0x6000)) != -817) {
		C.on_unmuted = true;
	}
	if (reg == 0x2014 && (was & 1) && !(value & 1)) {
		C.off_with_amp = C.off_with_amp || stage || C.waited_since_write < 1000;
		*at(0x10010) |= C.never_down ? 0 : 0x10000;
	}
	if (reg != C.stuck) {
		*at(reg) = value;
	}
	C.waited_since_write = 0;
}

static const char *
chip_xfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n)
{
	CHECK(ctx == &C, "the caller's context");
	C.messages++;
	if (C.fail_at != 0 && --C.fail_at == 0) {
		return "the bus failed";
	}
	memset(rx, C.dead ? 0xff : 0, n);
	if (n != 10 || tx[4] != 0 || tx[5] != 0) {
		C.bad_frame = true;
		return NULL;
	}
	uint32_t address = (uint32_t)tx[0] << 24 | (uint32_t)tx[1] << 16 | (uint32_t)tx[2] << 8 | tx[3];
	uint32_t value = (uint32_t)tx[6] << 24 | (uint32_t)tx[7] << 16 | (uint32_t)tx[8] << 8 | tx[9];
	uint32_t reg = address & 0x7fffffff;
	if (reg / 4 >= REGS || reg % 4 != 0) {
		C.bad_frame = true;
		return NULL;
	}
	if (C.dead) {
		return NULL;
	}
	if (address & 0x80000000u) {
		value = *at(reg);
		for (int i = 0; i < 4; i++) {
			rx[6 + i] = (uint8_t)(value >> (24 - 8 * i));
		}
	} else {
		chip_write(reg, value);
	}
	chip_settle();
	return NULL;
}

static void
chip_wait(void *ctx, uint32_t us)
{
	(void)ctx;
	C.waited += us;
	C.waited_since_write += us;
}

static const struct cs35l43 amp = { chip_xfer, chip_wait, &C };
static const struct cs35l43_port port = { 6144000, 32, 16, 1 };

static void
never(const char *when)
{
	CHECK(!C.bad_frame, when);
	CHECK(!C.bad_write, when);
	CHECK(!C.loud, when);
	CHECK(!C.boosted, when);
	CHECK(!C.bare, when);
	CHECK(!C.unlocked_on, when);
	CHECK(!C.on_unmuted, when);
	CHECK(!C.pll_order, when);
	CHECK(!C.setup_on, when);
	CHECK(!C.talks, when);
	CHECK(!C.masters, when);
	CHECK(!C.off_with_amp, when);
	CHECK(C.top_eighths <= -96 + 40, when);
}

static void
test_frames(void)
{
	uint8_t tx[10];
	static const uint8_t rd[10] = { 0x80, 0x01, 0x00, 0x10 }, wr[10] = { 0, 0, 0x74, 0x04, 0, 0, 0x11, 0x33, 0, 0 };
	static const uint8_t in[10] = { 9, 9, 9, 9, 9, 9, 0x12, 0x34, 0x56, 0x78 };
	memset(tx, 0xee, sizeof(tx));
	cs35l43_frame(tx, 0x10010, false, 0xffffffff);
	CHECK(memcmp(tx, rd, 10) == 0, "a read's message");
	memset(tx, 0xee, sizeof(tx));
	cs35l43_frame(tx, 0x7404, true, 0x11330000);
	CHECK(memcmp(tx, wr, 10) == 0, "a write's message");
	CHECK(cs35l43_value(in) == 0x12345678, "the value in an answer");
	CHECK(cs35l43_volume_bits(-817) == 0x4cfu << 3 && cs35l43_volume_of(0x4cfu << 3 | 0x8007) == -817, "silence");
	CHECK(cs35l43_volume_of(0x60u << 3) == 96 && cs35l43_volume_of(0) == 0, "volumes above and at 0 dB");
	CHECK(cs35l43_volume_bits(-96) == 0x7a0u << 3, "-12 dB");
}

/* every register of the chip, every bit: what may be written at all, and to what */
static void
test_gate(void)
{
	for (uint32_t reg = 0; reg < 0x10400; reg += 4) {
		chip_new();
		const char *why = cs35l43_update(&amp, reg, 0x80000000u, 0x80000000u);
		bool may = reg == 0x7404 || reg == 0x4808;      /* the two whose top bit is ours; the first refuses the value */
		CHECK(why != NULL || may, "a write outside the list");
		CHECK(!may || (reg == 0x4808 ? why != NULL : is(why, "a value this driver never gives the amplifier")), "the top bit");
		CHECK(C.writes == 0, "nothing reaches the chip");
	}
	static const uint32_t never_regs[] = { 0x20, 0x40, 0x44, 0x400, 0x51c, 0x2020, 0x2034, 0x201c, 0x2084, 0x7418, 0x4814, 0x10018, 0x2000000, 0x2bc1000 };
	for (unsigned i = 0; i < sizeof(never_regs) / sizeof(never_regs[0]); i++) {
		chip_new();
		CHECK(is(cs35l43_update(&amp, never_regs[i], 1, 1), "not a write this driver makes to the amplifier") && C.messages == 0, "a register nobody writes");
		CHECK(!cs35l43_may_hold(never_regs[i], 0), "a register nobody writes holds nothing");
	}
	/* bits beyond a register's own */
	chip_new();
	CHECK(cs35l43_update(&amp, 0x2014, 3, 1) != NULL && cs35l43_update(&amp, 0x6c04, 0x1e0, 0x200) != NULL && C.messages == 0, "a mask or bits too wide");
	/* the gain: 0 to 5 dB of the field's 32 */
	for (uint32_t db = 0; db < 32; db++) {
		chip_new();
		const char *why = cs35l43_update(&amp, 0x6c04, 0x3e0, db << 5);
		CHECK((why == NULL) == (db <= 5), "the gain's cap");
		CHECK(*at(0x6c04) == (db <= 5 ? ((0x273u & ~0x3e0u) | db << 5) : 0x273u), "the gain written");
	}
	/* the volume: every code, with and without the filter, and inverted */
	for (uint32_t code = 0; code < 0x800; code++) {
		int v = code > 1023 ? (int)code - 2048 : (int)code;
		CHECK(cs35l43_may_hold(0x6000, 0x8000 | code << 3) == (v <= -96 && v >= -817), "the volume's cap");
		CHECK(!cs35l43_may_hold(0x6000, code << 3) && !cs35l43_may_hold(0x6000, 0xc000 | code << 3), "without the filter, or inverted");
	}
	for (int v = -900; v <= 200; v++) {
		chip_new();
		*at(0x6000) = 0x8002 | 0x4cfu << 3;
		CHECK((cs35l43_volume(&amp, v) == NULL) == (v <= -96 && v >= -817), "a volume asked for");
		CHECK(volume_of(*at(0x6000)) == (v <= -96 && v >= -817 ? v : -817), "the volume in the chip");
	}
	/* the blocks: the measurements on, the boost off */
	for (uint32_t bits = 0; bits < 0x4000; bits++) {
		CHECK(cs35l43_may_hold(0x2018, bits) == ((bits & 0x3700) == 0x3700 && !(bits & 0x30)), "the blocks");
	}
	for (uint32_t v = 0; v < 128; v++) {
		CHECK(cs35l43_may_hold(0x3808, v) == (v <= 0x10), "the boost's peak");
		CHECK(cs35l43_may_hold(0x7424, v) == (v == 1 || v == 3), "the DC watchdog");
		CHECK(cs35l43_may_hold(0x4808, v) == ((v & 0x77) == 0), "the port's clocks from the other side");
		CHECK(cs35l43_may_hold(0x4800, v) == ((v & 0xf) == 0), "nothing sent on the port");
		CHECK(cs35l43_may_hold(0x4c00, v) == ((v & 0x3f) <= 8), "the samples from the port");
		CHECK(cs35l43_may_hold(0x2c0c, v) == ((v & 0x1f) <= 3), "the sample rate");
	}
	for (int bit = 0; bit < 32; bit++) {
		CHECK(!cs35l43_may_hold(0x7404, 0x11330000u ^ 1u << bit), "the erratum's one value");
	}
	CHECK(cs35l43_may_hold(0x7404, 0x11330000u), "the erratum");
	/* bits of others kept, a write that did not take said */
	chip_new();
	CHECK(cs35l43_update(&amp, 0x4820, 0x3f, 1) == NULL && *at(0x4820) == 0x01010101, "the other slots kept");
	C.stuck = 0x4820;
	CHECK(is(cs35l43_update(&amp, 0x4820, 0x3f, 2), "the amplifier did not keep what was written"), "a write that did not take");
}

static void
test_look(void)
{
	struct cs35l43_state s;
	chip_new();
	CHECK(cs35l43_look(&amp, &s) == NULL && C.writes == 0, "a look");
	CHECK(s.id == 0x35a43 && s.revision == 0xa0 && s.global == 0 && s.blocks == 0x3721 && s.blocks2 == 0x01000011 && s.amp == 0x4002 &&
	    s.gain == 0x273 && s.dc_watch == 6 && s.event1 == 0x08000000 && s.event2 == 0 && s.event3 == 0, "what it read");
	*at(0) = 0x35a430;
	*at(0x10014) = 0x100;
	CHECK(cs35l43_look(&amp, &s) == NULL && s.event2 == 0x100, "the ID's other spelling");
	*at(0x10018) = 0x40000;
	CHECK(is(cs35l43_look(&amp, &s), "the amplifier's own trim did not load") && s.event3 == 0x40000, "the trim");
	*at(0) = 0x35a40;
	CHECK(is(cs35l43_look(&amp, &s), "the chip there does not say it is a CS35L43"), "a relative");
	*at(0) = 0;
	CHECK(is(cs35l43_look(&amp, &s), "nothing answers: no supply, held in reset, or the bus does not reach it") && s.id == 0, "zeros");
	C.dead = true;
	CHECK(is(cs35l43_look(&amp, &s), "nothing answers: no supply, held in reset, or the bus does not reach it"), "ones");
	for (int at_message = 1; at_message <= 11; at_message++) {
		chip_new();
		C.fail_at = at_message;
		CHECK(is(cs35l43_look(&amp, &s), "the bus failed") && C.messages == (unsigned)at_message, "a bus that fails in a look");
	}
}

static void
test_setup(void)
{
	static const struct { uint32_t hz, code, windows; } clocks[] = {
		{ 1536000, 0x1b, 115 << 12 | 71 }, { 3072000, 0x21, 60 << 12 | 36 }, { 6144000, 0x28, 33 << 12 | 18 },
		{ 12288000, 0x33, 33 << 12 | 18 }, { 24576000, 0x3b, 33 << 12 | 18 } };
	for (unsigned i = 0; i < 5; i++) {
		struct cs35l43_port p = { clocks[i].hz, 16, 16, 1 };
		chip_new();
		*at(0x2014) = 1;                /* left on by somebody, loud */
		C.loud = false;
		CHECK(cs35l43_setup(&amp, &p) == NULL, "set up");
		CHECK(C.global_first, "off before anything else");
		CHECK(*at(0x2014) == 0 && *at(0x2018) == 0x3700 && *at(0x201c) == 0x01000011, "off, its measurements on, its own guards as they were");
		CHECK(*at(0x6000) == (0x8002u | 0x4cfu << 3) && *at(0x6c04) == (0x413u | 5u << 5), "silent, the filter in, 5 dB");
		CHECK(*at(0x3808) == 0x10 && *at(0x7424) == 3 && *at(0x7404) == 0x11330000, "the peak, the watchdog, the erratum");
		CHECK(*at(0x2c04) == (0x10 | clocks[i].code << 5), "the PLL on the bit clock, its loop closed");
		CHECK(*at(0x2d10) == clocks[i].windows && *at(0x2c0c) == 3, "the windows and the rate");
		CHECK(*at(0x4808) == 0x10100000 && *at(0x4820) == 0x01010101 && *at(0x4840) == 16, "the port: DSP A, both clocks from the other side");
		CHECK(*at(0x4800) == 0x10000 && *at(0x4c00) == 8, "one channel in, none out, and to the output stage");
		CHECK(!C.pll_order && !C.bad_write && !C.bad_frame, "in order");
	}
	chip_new();
	CHECK(cs35l43_setup(&amp, &port) == NULL && *at(0x4808) == 0x20200000 && *at(0x4840) == 16, "32-bit slots");
	static const struct cs35l43_port wrong[] = { { 6000000, 32, 16, 0 }, { 0, 32, 16, 0 }, { 6144000, 32, 16, 4 }, { 1536000, 32, 16, 1 },
		{ 6144000, 0, 0, 0 }, { 6144000, 32, 0, 0 }, { 6144000, 16, 24, 0 }, { 12288000, 48, 16, 0 }, { 3072000, 32, 16, 2 } };
	for (unsigned i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
		chip_new();
		CHECK(is(cs35l43_setup(&amp, &wrong[i]), "not a port this driver sets the amplifier up for") && C.messages == 0, "a port that cannot be");
	}
	struct cs35l43_port last = { 6144000, 32, 32, 3 };
	chip_new();
	CHECK(cs35l43_setup(&amp, &last) == NULL && (*at(0x4820) & 0x3f) == 3, "the frame's last slot");
	for (int at_message = 1; at_message <= 60; at_message++) {
		chip_new();
		C.fail_at = at_message;
		CHECK(is(cs35l43_setup(&amp, &port), "the bus failed") && C.messages == (unsigned)at_message, "a bus that fails while it is set up");
		CHECK(!(*at(0x2014) & 1), "still off");
	}
}

static void
ready(void)
{
	chip_new();
	C.bclk = 6144000;
	CHECK(cs35l43_setup(&amp, &port) == NULL, "set up");
}

/* both halves; after the first one the output stage has never been on */
static const char *
turn_on(const struct cs35l43 *c, int eighths)
{
	const char *why = cs35l43_ready(c);
	CHECK(C.top_eighths == -100000 && *at(0x2014) == (why == NULL), "the first half opens nothing");
	return why != NULL ? why : cs35l43_open(c, eighths);
}

static void
test_start(void)
{
	ready();
	CHECK(turn_on(&amp, -96) == NULL, "on");
	CHECK(*at(0x2014) == 1 && *at(0x2018) == 0x3701 && volume_of(*at(0x6000)) == -96, "on, at -12 dB");
	CHECK(C.top_eighths == -56, "7 dB under full scale, the most there is");
	CHECK(cs35l43_check(&amp) == NULL, "nothing tripped");
	*at(0x10010) |= 0x08000000;
	CHECK(is(cs35l43_check(&amp), "the amplifier found its output shorted"), "a short while playing");
	CHECK(cs35l43_stop(&amp) == NULL, "off");
	CHECK(*at(0x2014) == 0 && *at(0x2018) == 0x3700 && volume_of(*at(0x6000)) == -817, "off and silent");
	never("a start and a stop");

	ready();
	CHECK(turn_on(&amp, -817) == NULL && C.top_eighths == -777 && cs35l43_stop(&amp) == NULL, "on in silence");
	never("silence");

	/* no clock: what this phone has while nothing runs on the AoC */
	ready();
	C.bclk = 0;
	CHECK(is(turn_on(&amp, -96), "no bit clock at the amplifier's port"), "no clock");
	CHECK(C.top_eighths == -100000 && *at(0x2014) == 0 && *at(0x2018) == 0x3700, "the output stage never on");
	CHECK(C.waited >= 20000 && C.waited <= 40000, "20 ms given to the PLL");
	never("no clock");
	ready();
	C.bclk = 3072000;
	CHECK(is(turn_on(&amp, -96), "no bit clock at the amplifier's port") && C.top_eighths == -100000, "another clock than the one set up");

	/* a lock seen long ago is no lock */
	ready();
	C.bclk = 0;
	*at(0x10014) = 1;
	CHECK(is(turn_on(&amp, -96), "no bit clock at the amplifier's port"), "an old lock");

	static const int loud[] = { -95, 0, 96, 1000, -818, -2048 + 96 };
	for (unsigned i = 0; i < sizeof(loud) / sizeof(loud[0]); i++) {
		ready();
		C.messages = 0;
		CHECK(is(turn_on(&amp, loud[i]), "a value this driver never gives the amplifier") && C.top_eighths == -100000 && *at(0x2014) == 0, "too loud");
	}

	/* a chip that went through its reset meanwhile, one register at a time */
	static const struct { uint32_t reg, value; } lost[] = { { 0x2018, 0x3721 }, { 0x2018, 0x3300 }, { 0x6000, 0x4002 }, { 0x6c04, 0x273 }, { 0x3808, 0x4a }, { 0x7424, 0 }, { 0x7404, 0 } };
	for (unsigned i = 0; i < sizeof(lost) / sizeof(lost[0]); i++) {
		ready();
		*at(lost[i].reg) = lost[i].value;
		CHECK(is(turn_on(&amp, -96), "the amplifier no longer has its limits"), "limits lost");
		CHECK(C.top_eighths == -100000 && *at(0x2014) == 0, "not turned on");
	}

	static const struct { uint32_t bit; const char *text; } trips[] = {
		{ 0x10000000, "the amplifier's DC watchdog tripped" }, { 0x08000000, "the amplifier found its output shorted" },
		{ 0x04000000, "the amplifier is too hot and shut its output" }, { 0x01000000, "the amplifier warns that it is hot" },
		{ 0x00400000, "the amplifier's boost converter is shorted" }, { 0x00200000, "the amplifier's boost voltage is too low" },
		{ 0x00100000, "the amplifier's boost voltage is too high" } };
	for (unsigned i = 0; i < sizeof(trips) / sizeof(trips[0]); i++) {
		ready();
		C.trip = trips[i].bit;
		CHECK(is(turn_on(&amp, -96), trips[i].text), "a protection that trips at once");
		CHECK(*at(0x2014) == 0 && *at(0x2018) == 0x3700 && C.top_eighths == -777, "off again before any volume");
		never("a trip");
	}
	ready();
	C.lose_clock = true;
	CHECK(is(turn_on(&amp, -96), "the amplifier lost its port's clock") && *at(0x2014) == 0, "the clock lost");
	CHECK(is(cs35l43_fault(0x00010002), "") == false && cs35l43_fault(0x00010002) == NULL, "other events are no faults");
	chip_new();
	*at(0x10010) = 0;
	*at(0x10014) = 8;
	CHECK(is(cs35l43_check(&amp), "the amplifier lost its port's clock"), "the PLL unlocked");

	ready();
	CHECK(turn_on(&amp, -200) == NULL, "on");
	C.never_down = true;
	*at(0x10010) = 0x10000;                 /* an old one */
	CHECK(is(cs35l43_stop(&amp), "the amplifier did not say it has powered down") && *at(0x2014) == 0, "a chip that does not say it is down");

	/* the bus failing at every message of a start, and of a stop */
	ready();
	C.messages = 0;
	CHECK(turn_on(&amp, -96) == NULL, "on");
	int start_messages = (int)C.messages;
	for (int at_message = 1; at_message <= start_messages; at_message++) {
		ready();
		C.fail_at = at_message;
		CHECK(is(turn_on(&amp, -96), "the bus failed"), "a bus that fails while it turns on");
		CHECK(*at(0x2014) == 0 && !(*at(0x2018) & 1), "off all the same");
		never("a bus that fails");
	}
	for (int at_message = 1; at_message <= 9; at_message++) {
		ready();
		CHECK(turn_on(&amp, -96) == NULL, "on");
		C.fail_at = at_message;
		CHECK(is(cs35l43_stop(&amp), "the bus failed"), "a bus that fails while it turns off");
		CHECK(*at(0x2014) == 0 || at_message >= 8, "the other steps made all the same");
		CHECK(*at(0x2014) == 0 || !(*at(0x2018) & 1), "never left with its output on");
	}
}

int
main(void)
{
	test_frames();
	test_gate();
	test_look();
	test_setup();
	test_start();
	printf("cs35l43_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
