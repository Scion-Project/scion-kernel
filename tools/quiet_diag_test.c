/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/quiet_diag_test.c: drivers/power/exynos/suspend/hakios.quiet_diag.h on a computer, under the address and
 * undefined-behaviour sanitizers (tools/quiet-diag-test.sh). Quieter diagnostics while the Galaxy S9's screen is off.
 *
 * What is checked:
 *   - with no boot-argument (0), or the screen on, or off for less than 10 s: every tick writes, the governor's period is
 *     cpufreq_gov_log='s;
 *   - the log: with the screen off, a write when herolog_off_s seconds have passed (capped at 600) or a quarter of the
 *     ring is waiting, whichever is first; a ring of unknown size always writes;
 *   - a model of the thread (a tick every 10 s, lines arriving at a random rate, the screen going off and on): the bytes
 *     waiting never reach the ring's size (no line is lost), the time between writes with the screen off never exceeds
 *     herolog_off_s + 10 s, with the screen on never 10 s, and with the rule on a dark phone writes less than a third
 *     as often as today;
 *   - the governor: never more often than cpufreq_gov_log=, at most 3600 s, none stays none.
 */
#include <stdint.h>
#include <stdio.h>

#include "../drivers/power/exynos/suspend/hakios.quiet_diag.h"

static unsigned long checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint32_t seed = 4242;

static uint32_t
rnd(void)
{
	seed = seed * 1664525u + 1013904223u;
	return seed >> 8;
}

static void
test_log(void)
{
	const uint32_t ring = 4u << 20;

	CHECK(qdiag_log_write_now(0, true, 1000000, 0, 0, ring), "no arg");
	CHECK(qdiag_log_write_now(60, false, 0, 0, 0, ring), "on");
	CHECK(qdiag_log_write_now(60, false, 1000000, 10, 0, ring), "on, whatever the time says");
	CHECK(qdiag_log_write_now(60, true, 9999, 0, 0, ring), "off 9.999 s");
	CHECK(!qdiag_log_write_now(60, true, 10000, 10, 100, ring), "off 10 s, 10 s since: written");
	CHECK(!qdiag_log_write_now(60, true, 60000, 50, 100, ring), "50 s since: written");
	CHECK(qdiag_log_write_now(60, true, 60000, 60, 100, ring), "60 s since: not written");
	CHECK(qdiag_log_write_now(60, true, 60000, 10, ring / 4, ring), "a quarter waiting: not written");
	CHECK(!qdiag_log_write_now(60, true, 60000, 10, ring / 4 - 1, ring), "under a quarter: written");
	CHECK(qdiag_log_write_now(60, true, 60000, 10, 0, 0), "a ring of unknown size: not written");
	CHECK(!qdiag_log_write_now(100000, true, 60000, 590, 0, ring), "capped: 590 s");
	CHECK(qdiag_log_write_now(100000, true, 60000, 600, 0, ring), "capped: 600 s");
	CHECK(qdiag_log_write_now(UINT32_MAX, true, UINT64_MAX, UINT32_MAX, UINT64_MAX, UINT32_MAX), "huge");
}

/* the thread's loop: returns writes done; checks the gaps and that nothing is lost */
static unsigned long
model(uint32_t off_s, uint32_t ring, uint32_t rate_most, bool dark)
{
	uint64_t waiting = 0, now_s = 0, off_since = 0;
	uint32_t since_write = 0;
	unsigned long writes = 0;
	bool off = dark;

	for (int tick = 0; tick < 50000; tick++) {
		now_s += 10;
		since_write += 10;
		if (!dark && rnd() % 30 == 0) {
			off = !off;
			off_since = now_s;
		}
		waiting += (uint64_t)(rnd() % (rate_most + 1)) * 10;       /* bytes of lines in these 10 s */
		CHECK(waiting < ring, "off_s %u: %llu bytes waiting in a ring of %u: lines lost", off_s, (unsigned long long)waiting, ring);
		if (qdiag_log_write_now(off_s, off, off ? (now_s - off_since) * 1000 : 0, since_write, waiting, ring)) {
			writes++;
			waiting = 0;
			since_write = 0;
		} else {
			CHECK(off && now_s - off_since >= 10, "off_s %u: a tick with the screen on (or just off) did not write", off_s);
			CHECK(since_write < (off_s > 600 ? 600 : off_s), "off_s %u: %u s without a write", off_s, since_write);
		}
	}
	return writes;
}

static void
test_model(void)
{
	const uint32_t ring = 4u << 20;
	unsigned long today, quiet;

	/* a quiet dark phone: ~300 bytes of lines a second */
	today = model(0, ring, 600, true);
	quiet = model(60, ring, 600, true);
	CHECK(today == 50000, "today: %lu writes in 50000 ticks", today);
	CHECK(quiet * 3 < today, "herolog_off_s=60: %lu writes against %lu", quiet, today);
	printf("a dark phone, 500000 s: %lu writes today, %lu with herolog_off_s=60\n", today, quiet);
	/* a noisy one (up to 60 KiB of lines a second: the quarter-ring rule must carry it), and the screen going on and off */
	(void)model(600, ring, 60000, true);
	(void)model(600, ring, 60000, false);
	(void)model(60, ring, 600, false);
	(void)model(20, ring, 6000, false);
}

static void
test_gov(void)
{
	CHECK(qdiag_gov_log_s(1, 0, true, 1000000) == 1, "no arg");
	CHECK(qdiag_gov_log_s(1, 30, false, 0) == 1, "on");
	CHECK(qdiag_gov_log_s(1, 30, true, 9999) == 1, "off 9.999 s");
	CHECK(qdiag_gov_log_s(1, 30, true, 10000) == 30, "off 10 s");
	CHECK(qdiag_gov_log_s(0, 30, true, 10000) == 0, "none stays none");
	CHECK(qdiag_gov_log_s(60, 30, true, 10000) == 60, "never more often");
	CHECK(qdiag_gov_log_s(1, 100000, true, 10000) == 3600, "capped");
	for (uint32_t base = 0; base < 100; base += 3) {
		for (uint32_t off = 0; off < 5000; off += 37) {
			for (uint64_t t = 0; t < 30000; t += 5000) {
				uint32_t got = qdiag_gov_log_s(base, off, true, t);

				CHECK(got >= base, "grid: more often (%u from %u)", got, base);
				CHECK(got == base || got <= QDIAG_GOV_OFF_S_MOST, "grid: %u s", got);
				CHECK(base != 0 || got == 0, "grid: lines where there were none");
				CHECK(qdiag_gov_log_s(base, off, false, t) == base, "grid: on");
			}
		}
	}
}

int
main(void)
{
	test_log();
	test_model();
	test_gov();
	printf("quiet-diag: %lu checks, %lu failed\n", checks, failures);
	return failures != 0;
}
