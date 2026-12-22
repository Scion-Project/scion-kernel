/* SPDX-License-Identifier: MIT-0 */
/*
 * The Galaxy S9 panel's reads (drivers/display/panel/s6e3ha8/hakios.s6e3ha8_rx.h) against a made-up DSIM and panel: an RX FIFO
 * whose words land at set moments of a pretend clock, and a panel that answers each request by a script -- among them
 * what phone 2 showed on every boot (an error report first, the answer late; an earlier answer still streaming in).
 * Each case checks the bytes, the tries and the time taken. Then the same cases with broken variants of the reads
 * (HA8_RX_MUTATION: the error report taken for a failure, no read-out and reset between tries, no wait for the words
 * after the first, B0 on the first try only, an answer of another length taken): each must be caught by some case.
 * usage: cc s6e3ha8_rx_test.c && ./a.out
 */
#include <stdio.h>
#include <string.h>

static unsigned ha8_rx_mutation;
#define HA8_RX_MUTATION(n) (ha8_rx_mutation == (n))
#include "../drivers/display/panel/s6e3ha8/hakios.s6e3ha8_rx.h"

#define FIFO_MAX 1024

/* the made-up DSIM: words, each landing at its moment (microseconds of the pretend clock) */
struct fake {
	uint64_t now;
	uint32_t word[FIFO_MAX];
	uint64_t when[FIFO_MAX];
	unsigned head, tail;
	uint8_t pending_offset;         /* B0's parameter for the next read, 0 none */
	unsigned requests, resets, offsets;
	int scenario;
	uint8_t reg_data[64];           /* what the register holds */
};

static uint64_t
last_landing(const struct fake *f)
{
	return f->tail > f->head ? f->when[f->tail - 1] : 0;
}

static void
land(struct fake *f, uint64_t when, uint32_t word)
{
	if (f->tail < FIFO_MAX) {
		f->when[f->tail] = when;
		f->word[f->tail++] = word;
	}
}

/* a long answer of `n' bytes (bytes from `from' of the register), its header at `t', a word each `gap' after */
static uint64_t
land_long(struct fake *f, uint64_t t, uint32_t n, uint32_t from, uint32_t gap)
{
	land(f, t, 0x1Cu | n << 8);
	for (uint32_t i = 0; i < n; i += 4) {
		uint32_t w = 0;

		for (uint32_t j = 0; j < 4 && i + j < n; j++) {
			w |= (uint32_t)f->reg_data[(from + i + j) % sizeof(f->reg_data)] << (8 * j);
		}
		t += gap;
		land(f, t, w);
	}
	return t;
}

static bool
pop(void *ctx, uint32_t *word, uint32_t us)
{
	struct fake *f = ctx;

	if (f->head == f->tail || f->when[f->head] > f->now + us) {
		f->now += us;
		return false;
	}
	if (f->when[f->head] > f->now) {
		f->now = f->when[f->head];
	}
	*word = f->word[f->head++];
	return true;
}

static bool
offset(void *ctx, uint8_t at)
{
	struct fake *f = ctx;

	f->pending_offset = at;
	f->offsets++;
	f->now += 5;
	return true;
}

enum { CLEAN, F3_LATE, STREAMING, REPORT_THEN_ANSWER, REPORT_SLOW, OFFSET_F3, WRONG_LENGTH, SILENT, SHORT };

static bool
request(void *ctx, uint8_t reg, uint32_t len)
{
	struct fake *f = ctx;
	const uint32_t from = f->pending_offset;
	uint64_t t = (last_landing(f) > f->now ? last_landing(f) : f->now) + 20;
	const unsigned k = f->requests++;

	(void)reg;
	f->pending_offset = 0;
	f->now += 10;
	switch (f->scenario) {
	case CLEAN:
		land(f, land_long(f, t, len, 0, 3) + 3, 0x08);
		break;
	case F3_LATE:   /* the first request: a report now, the answer 1.5 ms later; then clean */
		if (k == 0) {
			land(f, t, 0x04840002);
			land_long(f, t + 1500, len, 0, 30);
		} else {
			land_long(f, t, len, 0, 3);
		}
		break;
	case STREAMING: /* clean, but an earlier answer was still coming in when the first read began (set up below) */
		land_long(f, t, len, 0, 3);
		break;
	case REPORT_THEN_ANSWER:        /* every time: a report, then the answer */
		land(f, t, 0x04840002);
		land_long(f, t + 3, len, 0, 3);
		break;
	case REPORT_SLOW:               /* every time: a report, the answer 600 us after it */
		land(f, t, 0x04840002);
		land_long(f, t + 600, len, 0, 3);
		break;
	case OFFSET_F3:                 /* the first: a report alone; then the bytes from B0's offset (from 0 without it) */
		if (k == 0) {
			land(f, t, 0x04840002);
		} else {
			land_long(f, t, len, from, 3);
		}
		break;
	case WRONG_LENGTH:
		land_long(f, t, len - 4, 0, 3);
		break;
	case SILENT:
		break;
	case SHORT:
		land(f, t, 0x21u | (uint32_t)f->reg_data[0] << 8);
		break;
	}
	return true;
}

static void
reset(void *ctx)
{
	struct fake *f = ctx;

	f->resets++;
	while (f->head < f->tail && f->when[f->head] <= f->now) {      /* the FIFO's words that have landed */
		f->head++;
	}
	f->now += 10;
}

static unsigned failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; if (!quiet) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)

/* one case; the number of failed checks */
static unsigned
run(int scenario, bool quiet)
{
	const unsigned before = failures;
	struct fake f;
	struct ha8_rx_bus bus = { &f, pop, offset, request, reset };
	struct ha8_rx_said said;
	uint8_t buf[64];
	uint32_t len = 34;
	uint8_t at = 0;
	bool ok;

	memset(&f, 0, sizeof(f));
	f.scenario = scenario;
	for (unsigned i = 0; i < sizeof(f.reg_data); i++) {
		f.reg_data[i] = (uint8_t)(i * 29 + 7);
	}
	memset(buf, 0xEE, sizeof(buf));
	if (scenario == STREAMING) {    /* an earlier answer's header has landed, its 40 data words land 25 us apart */
		land(&f, 0, 0x1Cu | 160u << 8);
		for (unsigned i = 0; i < 40; i++) {
			land(&f, 25 * (i + 1), 0x3e3f5a54);
		}
	}
	if (scenario == OFFSET_F3) {
		at = 40;
		len = 15;
	}
	if (scenario == SHORT) {
		len = 1;
	}
	ok = ha8_rx_read(&bus, 0xC8, at, buf, len, &said);

	switch (scenario) {
	case SILENT:
	case WRONG_LENGTH:
		CHECK(!ok, "case %d: no read should succeed", scenario);
		CHECK(said.tries == HA8_RX_TRIES, "case %d: %u tries, not %u", scenario, said.tries, HA8_RX_TRIES);
		CHECK(f.now < 50000, "case %d: %llu us, not bounded", scenario, (unsigned long long)f.now);
		CHECK(said.last.why != 0, "case %d: no reason", scenario);
		break;
	default:
		CHECK(ok, "case %d: failed (%s, %u tries, first %08x)", scenario, said.last.why ? said.last.why : "-", said.tries,
		    said.last.first);
		for (uint32_t i = 0; i < len; i++) {
			CHECK(buf[i] == f.reg_data[(at + i) % sizeof(f.reg_data)], "case %d: byte %u %02x, not %02x", scenario, i,
			    buf[i], f.reg_data[(at + i) % sizeof(f.reg_data)]);
		}
		CHECK(buf[len] == 0xEE, "case %d: a byte past the %u asked written", scenario, len);
		CHECK(f.now < 50000, "case %d: %llu us", scenario, (unsigned long long)f.now);
		break;
	}
	switch (scenario) {
	case CLEAN:
	case REPORT_THEN_ANSWER:
	case REPORT_SLOW:
	case SHORT:
		CHECK(said.tries == 1 && f.resets == 0, "case %d: %u tries, %u resets, not 1 and 0", scenario, said.tries, f.resets);
		break;
	case F3_LATE:
	case STREAMING:
	case OFFSET_F3:
		CHECK(said.tries == 2 && f.resets == 1, "case %d: %u tries, %u resets, not 2 and 1", scenario, said.tries, f.resets);
		break;
	}
	if (scenario == F3_LATE || scenario == REPORT_THEN_ANSWER || scenario == REPORT_SLOW) {
		CHECK(said.report == 0x04840002, "case %d: the report not kept (%08x)", scenario, said.report);
	}
	if (scenario == OFFSET_F3) {
		CHECK(f.offsets == said.tries, "B0 sent %u times for %u tries", f.offsets, said.tries);
	}
	if (scenario == STREAMING) {
		CHECK(said.drained >= 40, "only %u stale words read out", said.drained);
	}
	return failures - before;
}

int
main(void)
{
	static const char *names[] = { "clean", "F3: report, answer late", "an earlier answer streaming", "report then answer",
		"report, answer 600 us on", "offset read, F3", "another length", "no answer", "short answer" };
	const int cases = 9;
	unsigned checks_failed;

	for (int c = 0; c < cases; c++) {
		unsigned n = run(c, false);

		printf("%-32s %s\n", names[c], n ? "FAILED" : "ok");
	}
	checks_failed = failures;

	/* the broken variants: each caught by some case */
	for (unsigned v = 1; v <= 5; v++) {
		unsigned caught = 0;

		ha8_rx_mutation = v;
		for (int c = 0; c < cases; c++) {
			caught += run(c, true) ? 1 : 0;
		}
		ha8_rx_mutation = 0;
		printf("broken variant %u: caught by %u case(s)\n", v, caught);
		if (caught == 0) {
			checks_failed++;
			printf("FAIL: broken variant %u not caught\n", v);
		}
	}
	printf("%s\n", checks_failed ? "FAILED" : "all ok");
	return checks_failed ? 1 : 0;
}
