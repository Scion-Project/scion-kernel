/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/ssp_lcd_test.c: drivers/input/ssp/sensors/hakios.ssp_lcd.h on a computer, under the address and undefined-behaviour
 * sanitizers (tools/ssp-lcd-test.sh). The Galaxy S9's sensor hub told whether the screen is on (docs/ios27/SLEEP.md).
 *
 * What is checked:
 *   - shub_lcd=0: no message, ever; no period changed;
 *   - only 0xD1 and 0xD2 are ever asked for;
 *   - SLEEP only after the screen has been off for 2 s; a lock undone within 2 s sends nothing at all;
 *   - WAKEUP at the first turn after the screen is on, with no settle time;
 *   - a message taken is not sent again; messages alternate (never SLEEP after SLEEP, WAKEUP after WAKEUP);
 *   - not taken: tried again no sooner than 1 s later; SLEEP given up after three tries and tried afresh after the
 *     screen has been on in between; WAKEUP tried until taken;
 *   - the off period: only with shub_lcd=2, never shorter than the sensor's own, 200 to 1000 ms, off stays off, the kept
 *     sensors (proximity by default) untouched;
 *   - a random walk of 300000 turns against a model of the hub: the hub is never asleep at a turn where the screen has
 *     been on for a second and it has taken messages for a second, and at most one message a second is sent to a hub that takes none.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../drivers/input/ssp/sensors/hakios.ssp_lcd.h"

static unsigned long checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint32_t seed = 777;

static uint32_t
rnd(void)
{
	seed = seed * 1664525u + 1013904223u;
	return seed >> 8;
}

static void
test_basic(void)
{
	struct slcd s;
	uint8_t m;

	/* the rule off */
	memset(&s, 0, sizeof(s));
	for (uint64_t t = 0; t < 100000; t += 100) {
		CHECK(slcd_step(&s, 0, (t / 5000) & 1, t % 5000, t) == 0, "mode 0 sent something");
	}
	/* on at start: nothing to say */
	memset(&s, 0, sizeof(s));
	CHECK(slcd_step(&s, 1, false, 0, 1000) == 0, "on at start");
	/* off: not before 2 s, then SLEEP, once */
	CHECK(slcd_step(&s, 1, true, 0, 2000) == 0, "off 0 ms");
	CHECK(slcd_step(&s, 1, true, 1999, 3999) == 0, "off 1999 ms");
	m = slcd_step(&s, 1, true, 2000, 4000);
	CHECK(m == SLCD_MSG_SLEEP, "off 2 s: %#x", m);
	slcd_result(&s, m, true, 4000);
	CHECK(slcd_step(&s, 1, true, 2100, 4100) == 0, "SLEEP twice");
	CHECK(slcd_step(&s, 1, true, 3600000, 3604000) == 0, "SLEEP an hour later");
	/* on: WAKEUP at the first turn, once */
	m = slcd_step(&s, 1, false, 0, 3604001);
	CHECK(m == SLCD_MSG_WAKEUP, "on: %#x", m);
	slcd_result(&s, m, true, 3604001);
	CHECK(slcd_step(&s, 1, false, 0, 3604100) == 0, "WAKEUP twice");
	/* a lock undone within 2 s: nothing at all */
	memset(&s, 0, sizeof(s));
	for (uint64_t t = 0; t < 1900; t += 100) {
		CHECK(slcd_step(&s, 1, true, t, 10000 + t) == 0, "bounce: sent while off %llu ms", (unsigned long long)t);
	}
	CHECK(slcd_step(&s, 1, false, 0, 12000) == 0, "bounce: sent at on");
	/* off again while the hub is asleep and just woken: the settle time holds again */
	memset(&s, 0, sizeof(s));
	m = slcd_step(&s, 2, true, 5000, 5000);
	slcd_result(&s, m, true, 5000);
	CHECK(s.told_off, "asleep");
	CHECK(slcd_step(&s, 2, false, 0, 6000) == SLCD_MSG_WAKEUP, "wake");
	slcd_result(&s, SLCD_MSG_WAKEUP, true, 6000);
	CHECK(slcd_step(&s, 2, true, 100, 6200) == 0, "off again 100 ms");
}

static void
test_not_taken(void)
{
	struct slcd s;
	unsigned sent = 0;
	uint64_t last = 0;

	/* SLEEP never taken: three tries, a second apart, then quiet */
	memset(&s, 0, sizeof(s));
	for (uint64_t t = 10000; t < 60000; t += 100) {
		uint8_t m = slcd_step(&s, 1, true, t, t);

		if (m != 0) {
			CHECK(m == SLCD_MSG_SLEEP, "wrong message %#x", m);
			CHECK(sent == 0 || t - last >= SLCD_RETRY_MS, "tried again after %llu ms", (unsigned long long)(t - last));
			last = t;
			sent++;
			slcd_result(&s, m, false, t);
		}
	}
	CHECK(sent == SLCD_SLEEP_TRIES, "SLEEP tried %u times", sent);
	CHECK(!s.told_off, "told_off without a message taken");
	/* the screen on (nothing to send: the hub never slept), off again: three fresh tries */
	CHECK(slcd_step(&s, 1, false, 0, 60000) == 0, "WAKEUP to a hub that never slept");
	sent = 0;
	for (uint64_t t = 70000; t < 90000; t += 100) {
		uint8_t m = slcd_step(&s, 1, true, t - 62000, t);

		if (m != 0) {
			sent++;
			slcd_result(&s, m, false, t);
		}
	}
	CHECK(sent == SLCD_SLEEP_TRIES, "after on and off again: %u tries", sent);
	/* WAKEUP not taken: tried once a second until it is */
	memset(&s, 0, sizeof(s));
	slcd_result(&s, SLCD_MSG_SLEEP, true, 0);
	s.want_off = true;
	sent = 0;
	last = 0;
	for (uint64_t t = 100000; t < 130000; t += 100) {
		uint8_t m = slcd_step(&s, 1, false, 0, t);

		if (m != 0) {
			CHECK(m == SLCD_MSG_WAKEUP, "wrong message %#x", m);
			CHECK(sent == 0 || t - last >= SLCD_RETRY_MS, "WAKEUP tried again after %llu ms", (unsigned long long)(t - last));
			last = t;
			sent++;
			slcd_result(&s, m, sent == 20, t);
		}
	}
	CHECK(sent == 20 && !s.told_off, "WAKEUP: %u tries, asleep %d", sent, s.told_off);
}

static void
test_period(void)
{
	CHECK(slcd_off_period(0, 1, 0x80, 20, 1000) == 20, "mode 0");
	CHECK(slcd_off_period(1, 1, 0x80, 20, 1000) == 20, "mode 1");
	CHECK(slcd_off_period(2, 1, 0x80, 20, 1000) == 1000, "mode 2");
	CHECK(slcd_off_period(2, 7, 0x80, 200, 1000) == 200, "proximity kept");
	CHECK(slcd_off_period(2, 1, 0x80, 0, 1000) == 0, "off stays off");
	CHECK(slcd_off_period(2, 1, 0x80, 20, 1) == 200, "at least 200");
	CHECK(slcd_off_period(2, 1, 0x80, 20, 99999) == 1000, "at most 1000");
	CHECK(slcd_off_period(2, 1, 0x80, 1000, 500) == 1000, "never faster than its own");
	CHECK(slcd_off_period(2, 36, 0, 20, 1000) == 20, "a sensor past 31: untouched, no shift out of range");
	for (uint32_t id = 0; id < 40; id++) {
		for (uint32_t cur = 0; cur <= 1200; cur += 5) {
			for (uint32_t off = 0; off <= 2000; off += 100) {
				uint32_t got = slcd_off_period(2, id, SLCD_KEEP_DEFAULT, cur, off);

				CHECK(got >= cur, "grid: sensor %u faster (%u from %u)", id, got, cur);
				CHECK(got == cur || got <= SLCD_OFF_MS_MOST, "grid: %u ms asked", got);
				CHECK(cur != 0 || got == 0, "grid: a sensor turned on");
			}
		}
	}
}

static void
test_walk(void)
{
	struct slcd s;
	bool off = false, hub_asleep = false, deaf = false;
	uint64_t now = 0, changed = 0, last_sent = 0, heard = 0;
	unsigned long sleeps = 0, wakes = 0;
	uint8_t last_taken = 0;

	memset(&s, 0, sizeof(s));
	for (int i = 0; i < 300000; i++) {
		uint8_t m;

		now += 100;
		if (rnd() % 40 == 0) {
			off = !off;
			changed = now;
		}
		if (rnd() % 500 == 0) {
			deaf = !deaf;
			heard = now;
		}
		m = slcd_step(&s, 1 + (uint32_t)(i & 1), off, off ? now - changed : 0, now);
		CHECK(m == 0 || m == SLCD_MSG_WAKEUP || m == SLCD_MSG_SLEEP, "walk: message %#x", m);
		if (m != 0) {
			CHECK(m != SLCD_MSG_SLEEP || (off && now - changed >= SLCD_SETTLE_MS), "walk: SLEEP with the screen %s for %llu ms",
			    off ? "off" : "on", (unsigned long long)(now - changed));
			CHECK(m != SLCD_MSG_WAKEUP || !off || now - changed >= SLCD_SETTLE_MS, "walk: WAKEUP with the screen off");
			if (deaf) {
				CHECK(last_sent == 0 || now - last_sent >= SLCD_RETRY_MS || s.tries == 0, "walk: a deaf hub asked twice within a second");
			} else {
				CHECK(m != last_taken, "walk: %#x taken twice running", m);
				last_taken = m;
				hub_asleep = m == SLCD_MSG_SLEEP;
				sleeps += m == SLCD_MSG_SLEEP;
				wakes += m == SLCD_MSG_WAKEUP;
			}
			last_sent = now;
			slcd_result(&s, m, !deaf, now);
		}
		CHECK(!(hub_asleep && !off && !deaf && now - changed >= 1000 && now - heard >= SLCD_RETRY_MS), "walk: the hub asleep %llu ms after the screen came on",
		    (unsigned long long)(now - changed));
	}
	CHECK(sleeps > 500 && wakes > 500, "walk: %lu SLEEP, %lu WAKEUP", sleeps, wakes);
}

int
main(void)
{
	test_basic();
	test_not_taken();
	test_period();
	test_walk();
	printf("ssp-lcd: %lu checks, %lu failed\n", checks, failures);
	return failures != 0;
}
