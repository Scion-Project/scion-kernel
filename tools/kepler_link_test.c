/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's GNSS chip on the wire (drivers/gnss/kepler/hakios.kepler_link.h) on this machine: tools/kepler-link-test.sh
 * runs it. The chip is made up: it has bytes to say, raises its line for them, answers the phone's line when it is told to,
 * shifts 32-bit words the most significant bit first, and counts what a real one would not forgive.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.kepler_link.h"

static int failed;
#define CHECK(x) do { if (!(x)) { printf("kepler-link-test: line %d: %s\n", __LINE__, #x); failed++; } } while (0)

static struct {
	uint8_t say[40000];             /* what the chip has to say, in the order of its memory */
	size_t said, to_say;
	uint8_t heard[8192];
	size_t heard_n;
	bool stuck_high;                /* its line is high whatever happens; it says `idle` */
	uint8_t idle;
	bool answers;
	uint32_t answers_after_us;      /* from the phone's line going up */
	bool ours;                      /* the phone's line */
	uint64_t us, ours_up_us, pulse_us;
	unsigned pulses, shifts, shifts_low, sends, sends_not_answered, pad_fails_at, pad_calls, shift_fails_at;
	uint32_t shift_most, shift_odd;
	uint8_t got[40000];
	size_t got_n;
} c;
static struct kepler_link l;

static bool
line_high(void)
{
	return c.stuck_high || c.said < c.to_say || (c.ours && c.answers && c.us - c.ours_up_us >= c.answers_after_us);
}

static const char *
chip_line(void *ctx, bool *high)
{
	(void)ctx;
	if (c.pad_fails_at != 0 && ++c.pad_calls == c.pad_fails_at) {
		return "the pad is gone";
	}
	*high = line_high();
	return NULL;
}

static const char *
our_line(void *ctx, bool high)
{
	(void)ctx;
	if (high && !c.ours) {
		c.ours_up_us = c.us;
	}
	if (!high && c.ours) {
		c.pulses++;
		c.pulse_us = c.us - c.ours_up_us;
	}
	c.ours = high;
	return NULL;
}

/* one word at a time, as the chip's own block does: a word's most significant byte is the first on the wire */
static const char *
shift(void *ctx, const uint8_t *out, uint8_t *in, size_t n)
{
	(void)ctx;
	c.shifts++;
	if (c.shift_fails_at != 0 && c.shifts == c.shift_fails_at) {
		return "the bus is gone";
	}
	c.shift_most = n > c.shift_most ? (uint32_t)n : c.shift_most;
	c.shift_odd += n % 4 != 0;
	c.shifts_low += !line_high();
	if (out != NULL) {
		c.sends++;
		c.sends_not_answered += !c.ours || !line_high();
	}
	for (size_t i = 0; i + 4 <= n; i += 4) {
		uint32_t w = c.idle * 0x01010101u, o = 0;
		if (c.said < c.to_say) {
			w = 0;
			for (unsigned k = 0; k < 4; k++) {
				w |= (uint32_t)(c.said + k < c.to_say ? c.say[c.said + k] : 0) << (8 * k);
			}
			c.said += 4;
		}
		for (unsigned k = 0; k < 4; k++) {
			in[i + k] = (uint8_t)(w >> (24 - 8 * k));
			o |= (uint32_t)(out != NULL ? out[i + k] : 0) << (24 - 8 * k);
		}
		if (out != NULL && c.heard_n + 4 <= sizeof(c.heard)) {
			for (unsigned k = 0; k < 4; k++) {
				c.heard[c.heard_n++] = (uint8_t)(o >> (8 * k));
			}
		}
	}
	return NULL;
}

static void
wait_us(void *ctx, uint32_t us)
{
	(void)ctx;
	c.us += us;
}

static void
got(void *ctx, const uint8_t *b, size_t n)
{
	(void)ctx;
	if (c.got_n + n <= sizeof(c.got)) {
		memcpy(c.got + c.got_n, b, n);
	}
	c.got_n += n;
}

static void
fresh(size_t to_say)
{
	memset(&c, 0, sizeof(c));
	memset(&l, 0, sizeof(l));
	l.chip_line = chip_line;
	l.our_line = our_line;
	l.shift = shift;
	l.wait_us = wait_us;
	l.got = got;
	c.to_say = to_say;
	for (size_t i = 0; i < to_say; i++) {
		c.say[i] = (uint8_t)(i * 7 + (i >> 8) + 1);
	}
}

static void
receiving(void)
{
	const char *why = "x";
	size_t n = 1;

	fresh(0);
	CHECK(kepler_receive(&l, &n, &why) == KEPLER_DONE && n == 0 && why == NULL && c.shifts == 0 && c.pulses == 0);

	fresh(10);              /* less than a chunk: the rest is what the chip says when it has nothing */
	CHECK(kepler_receive(&l, &n, &why) == KEPLER_DONE && n == 64 && c.got_n == 64 && memcmp(c.got, c.say, 10) == 0);
	CHECK(c.pulses == 1 && c.pulse_us == 100 && !c.ours && c.shifts == 1);

	fresh(2048);
	CHECK(kepler_receive(&l, &n, &why) == KEPLER_DONE && n == 2048 && memcmp(c.got, c.say, 2048) == 0);
	CHECK(c.pulses == 1 && c.shifts == 32 && c.shift_most == 64 && c.shifts_low == 0);

	fresh(2049);
	CHECK(kepler_receive(&l, &n, &why) == KEPLER_DONE && n == 2112 && memcmp(c.got, c.say, 2049) == 0 && c.pulses == 2);

	fresh(20000);           /* the other direction gets its look in, and nothing is lost over it */
	CHECK(kepler_receive(&l, &n, &why) == KEPLER_DONE && n == 16384 && c.pulses == 8 && !c.ours);
	CHECK(kepler_receive(&l, &n, &why) == KEPLER_DONE && n == 20032 - 16384 && memcmp(c.got, c.say, 20000) == 0);

	/* a line that is high with nobody on the wire: given up after 2 KB, and never more than that at a time */
	for (unsigned idle = 0; idle < 256; idle += 0xff) {
		fresh(0);
		c.stuck_high = true;
		c.idle = (uint8_t)idle;
		CHECK(kepler_receive(&l, &n, &why) == KEPLER_NOBODY && why == NULL && c.shifts == 32 && c.got_n < 2048);
	}
	fresh(0);               /* one value that is not a dead wire's is the chip's business */
	c.stuck_high = true;
	c.idle = 0x55;
	CHECK(kepler_receive(&l, &n, &why) == KEPLER_DONE && n == 16384);
	fresh(4096);            /* zeros in between are the chip's too */
	memset(c.say + 100, 0, 1900);
	CHECK(kepler_receive(&l, &n, &why) == KEPLER_DONE && n == 4096 && memcmp(c.got, c.say, 4096) == 0);
	fresh(4096);
	memset(c.say + 100, 0, 1024);
	memset(c.say + 1200, 0, 1900);
	CHECK(kepler_receive(&l, &n, &why) == KEPLER_DONE && n == 4096);

	for (unsigned at = 1; at < 6; at++) {
		fresh(4096);
		c.pad_fails_at = at;
		CHECK(kepler_receive(&l, &n, &why) == KEPLER_FAULT && why != NULL && !c.ours && c.got_n == (at - 1) * 64);
		fresh(4096);
		c.shift_fails_at = at;
		CHECK(kepler_receive(&l, &n, &why) == KEPLER_FAULT && why != NULL && !c.ours && c.got_n == (at - 1) * 64);
	}
}

static void
sending(void)
{
	uint8_t m[KEPLER_SEND_MAX + 1];
	const char *why = "x";

	for (size_t i = 0; i < sizeof(m); i++) {
		m[i] = (uint8_t)(i * 13 + 5);
	}
	for (size_t n = 1; n <= 9; n++) {
		size_t whole = (n + 3) / 4 * 4;
		fresh(0);
		c.answers = true;
		c.answers_after_us = 3000;
		CHECK(kepler_send(&l, m, n, &why) == KEPLER_DONE && why == NULL && !c.ours);
		CHECK(c.heard_n == whole && memcmp(c.heard, m, n) == 0 && c.shift_odd == 0 && c.sends == 1 && c.sends_not_answered == 0);
		for (size_t i = n; i < whole; i++) {
			CHECK(c.heard[i] == 0);
		}
		CHECK(c.us >= 3000 && c.us < 3500 && c.got_n == whole);
	}
	fresh(0);
	c.answers = true;
	CHECK(kepler_send(&l, m, KEPLER_SEND_MAX, &why) == KEPLER_DONE && c.heard_n == 4096 && memcmp(c.heard, m, 4096) == 0);
	CHECK(c.us == 0);       /* a line that is high already is not waited for */

	/* the chip was about to speak: what it says meanwhile is not lost, and what is left comes after */
	fresh(100);
	CHECK(kepler_send(&l, m, 40, &why) == KEPLER_DONE && c.got_n == 40 && c.heard_n == 40);
	size_t n = 0;
	CHECK(kepler_receive(&l, &n, &why) == KEPLER_DONE && n == 64 && memcmp(c.got, c.say, 100) == 0);

	fresh(0);               /* a chip that is not running: nothing shifted, the line down again, 5 s and no more */
	CHECK(kepler_send(&l, m, 40, &why) == KEPLER_SILENT && why == NULL && c.shifts == 0 && !c.ours);
	CHECK(c.us >= 5000000 && c.us < 5001000);
	fresh(0);               /* ... one that takes nearly that long is waited for */
	c.answers = true;
	c.answers_after_us = 4900000;
	CHECK(kepler_send(&l, m, 40, &why) == KEPLER_DONE && c.sends == 1);

	fresh(0);
	c.answers = true;
	CHECK(kepler_send(&l, m, 0, &why) == KEPLER_REFUSED && kepler_send(&l, m, KEPLER_SEND_MAX + 1, &why) == KEPLER_REFUSED);
	CHECK(c.shifts == 0 && c.pulses == 0);
	fresh(0);
	c.answers = true;
	c.shift_fails_at = 1;
	CHECK(kepler_send(&l, m, 40, &why) == KEPLER_FAULT && why != NULL && !c.ours && c.got_n == 0);
	fresh(0);
	c.pad_fails_at = 3;
	CHECK(kepler_send(&l, m, 40, &why) == KEPLER_FAULT && why != NULL && !c.ours && c.shifts == 0);
}

int
main(void)
{
	receiving();
	sending();
	if (failed != 0) {
		return 1;
	}
	printf("kepler-link-test: the chip heard and spoken to, silent, stuck, and with the bus gone: as it should be\n");
	return 0;
}
