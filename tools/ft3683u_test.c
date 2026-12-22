// SPDX-License-Identifier: MIT-0
/*
 * drivers/input/touch/ft3683u/hakios.ft3683u.h and hakios.ft3683u_touch.h on a computer (tools/ft3683u-test.sh, under the
 * sanitizers): a model of the chip behind its SPI messages, which can be without power, busy, or give a wrong byte, and
 * takes note of anything that is not a read; then reports played the way a poller sees them. The checks restate the
 * registers and the layouts as numbers instead of taking them from the headers.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.ft3683u.h"
#include "hakios.ft3683u_touch.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
is(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

/* ---- the chip behind the bus ---- */

static struct chip {
	uint8_t reg[256], report[88];
	int line;                       /* 0 or 255: nobody drives it */
	int busy, garble;               /* the next so many messages: not taken, a wrong byte */
	int garble_at;
	const char *bus;                /* the bus's own failure */
	unsigned messages, not_a_read, waited, bad_length;
} C;

static uint16_t
crc_by_the_book(const uint8_t *d, size_t n)
{
	uint32_t crc = 0xffff;          /* CRC-16 with the polynomial unreflected, bits and result turned round */
	for (size_t i = 0; i < n; i++) {
		for (int b = 0; b < 8; b++) {
			uint32_t in = (d[i] >> b) & 1, top = (crc >> 15) & 1;
			crc = (crc << 1) & 0xffff;
			if (in ^ top) {
				crc ^= 0x1021;
			}
		}
	}
	uint16_t out = 0;
	for (int b = 0; b < 16; b++) {
		out |= (uint16_t)(((crc >> b) & 1) << (15 - b));
	}
	return out;
}

static const char *
chip_xfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n)
{
	(void)ctx;
	C.messages++;
	if (C.bus) {
		return C.bus;
	}
	size_t len = (size_t)tx[2] << 8 | tx[3];
	if (tx[1] != 0xa0) {
		C.not_a_read++;
	}
	if (n != len + 9) {
		C.bad_length++;
		return NULL;
	}
	for (size_t i = 4; i < n; i++) {
		C.not_a_read += tx[i] != 0;
	}
	memset(rx, C.line >= 0 ? C.line : 0x5a, n);
	if (C.line >= 0) {
		return NULL;
	}
	rx[3] = 0x02;                   /* a bit that says nothing */
	if (C.busy > 0) {
		C.busy--;
		rx[3] = C.busy & 1 ? 0x80 : 0x20;
	}
	for (size_t i = 0; i < len; i++) {
		rx[7 + i] = tx[0] == 1 ? C.report[i % 88] : C.reg[(tx[0] + i) & 0xff];
	}
	uint16_t crc = crc_by_the_book(rx + 7, len);
	rx[7 + len] = (uint8_t)crc;
	rx[8 + len] = (uint8_t)(crc >> 8);
	if (C.garble > 0) {
		C.garble--;
		rx[7 + (size_t)C.garble_at % (len + 2)] ^= 0x10;
	}
	return NULL;
}

static void
chip_wait(void *ctx, uint32_t us)
{
	(void)ctx;
	C.waited += us;
}

static const struct ft3683u bus = { chip_xfer, chip_wait, NULL };

static void
chip_new(void)
{
	memset(&C, 0, sizeof(C));
	C.line = -1;
	C.reg[0xa3] = 0x56;
	C.reg[0x9f] = 0x72;
	C.reg[0xa6] = 0x12;
	C.reg[0xad] = 0x34;
	C.reg[0xa8] = 0x9a;
	for (unsigned i = 0; i < 88; i++) {
		C.report[i] = (uint8_t)(i * 7 + 1);
	}
}

static void
bus_tests(void)
{
	uint8_t b[88];
	struct ft3683u_info info;
	CHECK(ft3683u_crc((const uint8_t *)"123456789", 9) == 0x6f91, "the checksum of the usual nine digits (CRC-16/MCRF4XX)");

	chip_new();
	CHECK(ft3683u_read(&bus, 0xa3, b, 1) == NULL && b[0] == 0x56 && C.messages == 1 && C.waited >= 150, "a register, and the select left high after it");
	CHECK(ft3683u_read(&bus, 1, b, 88) == NULL && memcmp(b, C.report, 88) == 0, "a whole report");
	for (size_t n = 1; n <= 88; n++) {
		memset(b, 0xee, sizeof(b));
		CHECK(ft3683u_read(&bus, 1, b, n) == NULL && memcmp(b, C.report, n) == 0 && (n == 88 || b[n] == 0xee), "every length");
	}
	CHECK(C.not_a_read == 0 && C.bad_length == 0, "nothing but reads, each as long as it says");
	unsigned before = C.messages;
	CHECK(is(ft3683u_read(&bus, 1, b, 89), "too much for one read of the touch chip") && ft3683u_read(&bus, 1, b, 0) != NULL && C.messages == before,
	    "too long, or nothing: not sent");

	/* tried again, three times at most */
	chip_new();
	C.busy = 2;
	CHECK(ft3683u_read(&bus, 0xa3, b, 1) == NULL && b[0] == 0x56 && C.messages == 3 && C.waited >= 450, "not taken twice, then read");
	chip_new();
	C.busy = 3;
	b[0] = 0xee;
	CHECK(is(ft3683u_read(&bus, 0xa3, b, 1), "the touch chip did not take the read") && C.messages == 3 && b[0] == 0xee, "not taken three times: given up, nothing handed out");
	for (int at = 0; at < 90; at++) {
		chip_new();
		C.garble = 3;
		C.garble_at = at;
		b[0] = 0xee;
		CHECK(is(ft3683u_read(&bus, 1, b, 88), "what the touch chip sent does not match its checksum") && b[0] == 0xee, "one wrong bit anywhere: nothing handed out");
		C.garble = 1;
		CHECK(ft3683u_read(&bus, 1, b, 88) == NULL && memcmp(b, C.report, 88) == 0, "and read whole the next time");
	}
	chip_new();
	C.bus = "the SPI bus did not start";
	CHECK(is(ft3683u_read(&bus, 1, b, 88), "the SPI bus did not start"), "the bus's own words");

	/* nobody there */
	chip_new();
	C.line = 0;
	for (size_t n = 1; n <= 88; n++) {
		CHECK(ft3683u_read(&bus, 1, b, n) != NULL, "a line held low is never an answer");
	}
	C.line = 255;
	for (size_t n = 1; n <= 88; n++) {
		CHECK(is(ft3683u_read(&bus, 1, b, n), "the touch chip did not take the read"), "nor one held high");
	}
	CHECK(ft3683u_identify(&bus, &info) != NULL, "no chip: said");

	/* who it is */
	chip_new();
	CHECK(ft3683u_identify(&bus, &info) == NULL && info.id_high == 0x56 && info.id_low == 0x72 && info.fw_major == 0x12 && info.fw_minor == 0x34 &&
	    info.vendor == 0x9a && info.work_mode == 0 && info.power_mode == 0, "identified, and its versions");
	CHECK(C.not_a_read == 0, "by reading alone");
	C.reg[0x9f] = 0x73;
	CHECK(is(ft3683u_identify(&bus, &info), "the touch chip is not an FT3683U") && info.id_low == 0x73, "another chip, and which");
	C.reg[0x9f] = 0x72;
	C.reg[0xa3] = 0x36;
	CHECK(is(ft3683u_identify(&bus, &info), "the touch chip is not an FT3683U"), "or by the other byte");
	C.reg[0x9f] = C.reg[0xa3] = 0;
	CHECK(is(ft3683u_identify(&bus, &info), "the touch chip answers without an ID: its firmware is not running"), "no firmware running");
	chip_new();
	C.reg[0] = 0x40;
	CHECK(is(ft3683u_identify(&bus, &info), "the touch chip is not in its normal mode"), "the factory's mode");
}

/* ---- reports ---- */

static struct ft3683u_fingers F;
static struct ft3683u_change ch[FT3683U_CHANGES_MAX];
static uint8_t R[88];

static void
hand_new(void)
{
	memset(&F, 0, sizeof(F));
	F.panel = (struct ft3683u_panel){ 1080, 2424 };
}

static void
report(unsigned format, unsigned count)
{
	memset(R, 0, sizeof(R));
	R[1] = (uint8_t)(format << 4 | count);
	if (format == 0) {
		memset(R + 3, 0xff, 60);
	}
}

/* x and y in sixteenths of a pixel */
static void
point2(unsigned slot, unsigned event, unsigned finger, unsigned x, unsigned y)
{
	uint8_t *b = R + 4 + slot * 8;
	b[0] = (uint8_t)(event << 6 | x >> 12);
	b[1] = (uint8_t)(x >> 4);
	b[2] = (uint8_t)(finger << 4 | y >> 12);
	b[3] = (uint8_t)(y >> 4);
	b[4] = (uint8_t)((x & 15) << 4 | (y & 15));
	b[5] = 0x21;
	b[6] = 0x43;
	b[7] = 0x80;
}

static void
point0(unsigned slot, unsigned event, unsigned finger, unsigned x, unsigned y)
{
	uint8_t *b = R + 3 + slot * 6;
	b[0] = (uint8_t)(event << 6 | x >> 8);
	b[1] = (uint8_t)x;
	b[2] = (uint8_t)(finger << 4 | y >> 8);
	b[3] = (uint8_t)y;
	b[4] = 0x21;
	b[5] = 0x43;
}

static void
stamp(uint32_t t)
{
	R[84] = (uint8_t)(t >> 24);
	R[85] = (uint8_t)(t >> 16);
	R[86] = (uint8_t)(t >> 8);
	R[87] = (uint8_t)t;
}

#define TAKE(ms) ft3683u_take(&F, R, ms, ch)
#define IS(i, t, f) (ch[i].type == (t) && ch[i].finger == (f))

static bool
nobody_down(void)
{
	bool any = false;
	for (int i = 0; i < 10; i++) {
		any |= F.down[i];
	}
	return !any && !ft3683u_any_down(&F);
}

static void
one_finger(void)
{
	hand_new();
	report(2, 1);
	point2(0, 0, 0, 0, 0);
	CHECK(TAKE(4) == 1 && IS(0, FT3683U_DOWN, 0) && ch[0].x == 0 && ch[0].y == 0, "down in the top left corner");
	point2(0, 2, 0, 1080 * 16 - 1, 2424 * 16 - 1);
	CHECK(TAKE(4) == 1 && IS(0, FT3683U_MOVE, 0) && ch[0].x == 65535 && ch[0].y == 65535, "moved to the bottom right one");
	point2(0, 2, 0, 540 * 16, 606 * 16);
	CHECK(TAKE(4) == 1 && ch[0].x == 32769 && ch[0].y == 16384, "half across, a quarter down");
	point2(0, 2, 0, 0x4285, 0x9702);
	CHECK(TAKE(4) == 1 && ch[0].x == 0x4285u * 65535 / 17279 && ch[0].y == (uint16_t)(0x9702ull * 65535 / 38783), "every bit of both");
	point2(0, 2, 0, 0xffff, 0xffff);
	CHECK(TAKE(4) == 1 && ch[0].x == 65535 && ch[0].y == 65535, "past the edge is the edge");
	CHECK(TAKE(4) == 0 && F.repeated == 1, "the same report again is nothing");
	stamp(77);
	CHECK(TAKE(4) == 0 && F.repeated == 1 && F.down[0], "a new one with the finger where it was: nothing to say, still down");
	point2(0, 1, 0, 5, 5);
	CHECK(TAKE(4) == 1 && IS(0, FT3683U_UP, 0) && ch[0].x == 65535 && ch[0].y == 65535 && nobody_down(), "up, where it was last");
	stamp(78);
	CHECK(TAKE(4) == 0, "up again: nothing");
	report(2, 1);
	point2(0, 2, 3, 100, 100);
	CHECK(TAKE(4) == 1 && IS(0, FT3683U_DOWN, 3), "first seen while already down: down");
	/* all of the panel, a pixel at a time: never backwards, never the same for two pixels */
	hand_new();
	int last = -1;
	for (unsigned x = 0; x < 1080; x++) {
		report(2, 1);
		point2(0, 2, 1, x * 16, x * 16);
		CHECK(TAKE(4) == 1 && ch[0].x > last, "each pixel its own place");
		last = ch[0].x;
	}
}

static void
many_fingers(void)
{
	hand_new();
	report(2, 10);
	for (unsigned i = 0; i < 10; i++) {
		point2(i, 0, 9 - i, 100 + i, 200 + i);
	}
	CHECK(TAKE(4) == 10 && IS(0, FT3683U_DOWN, 9) && IS(9, FT3683U_DOWN, 0), "ten at once");
	report(2, 3);
	point2(0, 2, 2, 5000, 5000);
	point2(1, 1, 5, 104, 204);
	point2(2, 2, 7, 102, 202);
	CHECK(TAKE(4) == 9 && IS(8, FT3683U_MOVE, 2) && F.down[2] && F.down[7] && !F.down[5], "one moved, one up, one still, seven gone without a word: those lift first");
	for (int i = 0; i < 8; i++) {
		CHECK(ch[i].type == FT3683U_UP && ch[i].finger != 2 && ch[i].finger != 7, "each of them once");
	}
	/* a finger up and another down in one report */
	report(2, 3);
	point2(0, 1, 2, 5000, 5000);
	point2(1, 0, 4, 40, 40);
	point2(2, 2, 7, 102, 202);
	CHECK(TAKE(4) == 2 && IS(0, FT3683U_UP, 2) && IS(1, FT3683U_DOWN, 4), "one up, another down");
}

static void
empty_reports(void)
{
	hand_new();
	report(2, 0);
	CHECK(TAKE(4) == 0 && F.empty_while_down == 0 && F.broken == 0, "no finger, none before");
	report(2, 1);
	point2(0, 0, 6, 800, 800);
	CHECK(TAKE(4) == 1, "a finger");
	report(2, 0);
	unsigned n = 0, ms = 0;
	for (; ms < 146; ms += 4) {
		n += TAKE(4);
	}
	CHECK(n == 0 && F.down[6] && F.empty_while_down == 37, "empty reports for less than 150 ms: still down");
	report(2, 1);
	point2(0, 2, 6, 800, 800);
	CHECK(TAKE(4) == 0 && F.down[6], "it is still there");
	report(2, 0);
	for (n = 0, ms = 0; ms < 146; ms += 4) {
		n += TAKE(4);
	}
	CHECK(n == 0 && F.down[6], "and the time starts over");
	CHECK(TAKE(4) == 1 && IS(0, FT3683U_UP, 6) && F.timed_out == 1 && nobody_down(), "150 ms of nothing: lifted");
	report(2, 1);
	point2(0, 2, 6, 800, 800);
	CHECK(TAKE(4) == 1 && IS(0, FT3683U_DOWN, 6), "and down again if it was there after all");
	report(2, 0);
	CHECK(TAKE(32) == 0 && TAKE(100) == 0 && TAKE(32) == 1, "the time is the caller's, not a count");
}

static void
broken_reports(void)
{
	hand_new();
	report(2, 1);
	point2(0, 0, 1, 800, 800);
	CHECK(TAKE(4) == 1, "a finger");
	for (unsigned f = 0; f < 16; f++) {
		if (f == 0 || f == 2) {
			continue;
		}
		report(0, 1);           /* one that would lift it in format 0 */
		point0(0, 1, 1, 50, 50);
		R[1] = (uint8_t)(f << 4 | 1);
		CHECK(TAKE(4) == 0 && F.down[1], "a format that is not known: dropped");
	}
	CHECK(F.broken == 14, "and counted");
	for (unsigned c = 11; c < 16; c++) {
		report(2, c);
		CHECK(TAKE(4) == 0 && F.down[1], "more points than fingers: dropped");
	}
	for (unsigned id = 10; id < 16; id++) {
		report(2, 2);
		point2(0, 0, 3, 80, 80);
		point2(1, 0, id, 80, 80);
		CHECK(TAKE(4) == 0 && !F.down[3] && F.down[1], "a finger that cannot be: the whole report dropped");
	}
	report(2, 2);
	point2(0, 0, 3, 80, 80);
	point2(1, 1, 3, 80, 80);
	CHECK(TAKE(4) == 0 && !F.down[3] && F.down[1], "one finger twice: dropped");
	CHECK(F.broken == 26, "all counted");
	memset(R, 0xff, sizeof(R));
	CHECK(TAKE(4) == 0 && F.down[1], "all ones: dropped");
	/* anything at all: never a finger out of range, never a change that does not follow */
	uint32_t seed = 12345;
	hand_new();
	bool down[10] = { false };
	for (int round = 0; round < 200000; round++) {
		for (unsigned i = 0; i < sizeof(R); i++) {
			seed = seed * 1103515245 + 12345;
			R[i] = (uint8_t)(seed >> 16);
		}
		R[1] = (uint8_t)((round & 1 ? 0x20 : 0) | (R[1] % 4));
		for (unsigned i = 0; i < 4; i++) {
			R[(round & 1 ? 6 : 5) + i * (round & 1 ? 8 : 6)] &= 0x7f;
		}
		unsigned n = TAKE(4);
		for (unsigned i = 0; i < n; i++) {
			bool ok = ch[i].finger < 10 && down[ch[i].finger] == (ch[i].type != FT3683U_DOWN);
			if (!ok) {
				CHECK(ok, "a change that does not follow from the one before");
				return;
			}
			down[ch[i].finger] = ch[i].type != FT3683U_UP;
		}
	}
	CHECK(memcmp(down, F.down, sizeof(down)) == 0, "two hundred thousand random reports");
}

static void
plain_reports(void)
{
	hand_new();
	report(0, 0);
	CHECK(TAKE(4) == 0 && F.broken == 0, "format 0, nobody");
	memset(R, 0, sizeof(R));
	CHECK(TAKE(4) == 0 && nobody_down() && F.broken == 0, "all zeroes: nobody");
	report(0, 0);
	point0(0, 0, 0, 0, 0);
	CHECK(TAKE(4) == 0 && nobody_down(), "a finger in the corner and a count of none: nobody");
	report(0, 2);
	point0(0, 0, 0, 0, 0);
	point0(1, 0, 9, 1079, 2423);
	CHECK(TAKE(4) == 2 && IS(0, FT3683U_DOWN, 0) && IS(1, FT3683U_DOWN, 9) && ch[1].x == 65535ull * 17264 / 17279 && ch[1].y == 65535ull * 38768 / 38783,
	    "two fingers, in panel pixels");
	report(0, 1);
	point0(0, 1, 0, 0, 0);
	point0(1, 2, 9, 1079, 2423);
	CHECK(TAKE(4) == 1 && IS(0, FT3683U_UP, 0) && F.down[9], "one up, one still");
	report(0, 0);
	point0(0, 1, 9, 1079, 2423);
	CHECK(TAKE(4) == 1 && IS(0, FT3683U_UP, 9) && nobody_down(), "the last one up");
	report(0, 10);
	for (unsigned i = 0; i < 10; i++) {
		point0(i, 0, i, i * 100, i * 200);
	}
	CHECK(TAKE(4) == 10 && ch[9].x == 65535ull * 900 * 16 / 17279 && ch[9].y == 65535ull * 1800 * 16 / 38783, "ten");
}

static void
lifting(void)
{
	hand_new();
	report(2, 2);
	point2(0, 0, 0, 160, 160);
	point2(1, 0, 8, 320, 320);
	CHECK(TAKE(4) == 2 && ft3683u_lift(&F, 0, ch) == 2 && IS(0, FT3683U_UP, 0) && IS(1, FT3683U_UP, 8) && nobody_down(), "every finger lifted when the chip is lost");
	CHECK(ch[1].x == 65535u * 320 / 17279 && ft3683u_lift(&F, 0, ch) == 0, "where it was, and once");
}

static void
back_to_pixels(void)
{
	unsigned off = 0;
	for (uint32_t x = 0; x < 1080 * 16; x++) {
		off += ft3683u_pixel(ft3683u_scale(x, 1080), 1080) != x / 16;
	}
	CHECK(off == 0, "every sixteenth across comes back as its own pixel");
	for (uint32_t y = 0; y < 2424 * 16; y++) {
		off += ft3683u_pixel(ft3683u_scale(y, 2424), 2424) != y / 16;
	}
	CHECK(off == 0, "and every one down");
	CHECK(ft3683u_pixel(0, 1080) == 0 && ft3683u_pixel(65535, 1080) == 1079 && ft3683u_pixel(65535, 2424) == 2423, "the edges");
}

int
main(void)
{
	bus_tests();
	one_finger();
	many_fingers();
	empty_reports();
	broken_reports();
	plain_reports();
	lifting();
	back_to_pixels();
	printf("ft3683u_test: %d checks, %d failed\n", checks, failed);
	return failed ? 1 : 0;
}
