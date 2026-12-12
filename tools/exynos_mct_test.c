/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/exynos_mct_test.c: drivers/power/exynos/hakios.exynos_mct.h on a computer, under the address and
 * undefined-behaviour sanitizers (tools/exynos-mct-test.sh). The Exynos 9810's multi-core timer, the part stage 2 of
 * docs/ios27/SLEEP.md needs first.
 *
 * What is checked:
 *   - the 64-bit counter joined from two words is refused when the low word carried between the two reads of the high
 *     one, and a reader looping on that never returns a value 2^32 off (a counter model ticking between reads);
 *   - the configured rate: 26 MHz with prescaler 0 and divider 0, halved per divider step, divided by prescaler + 1;
 *   - the measured rate: exact over 100 ms and over an hour, no overflow, 0 for no time; within 2000 ppm accepted,
 *     outside refused, both sides;
 *   - the comparator value: `ms` later at the rate, saturating at the top;
 *   - arming: START and the comparator's enable set, its auto-reload clear, no other bit changed, for every comparator
 *     and every starting value of a walk; disarming puts the comparator's bits and START back as they were;
 *   - a comparator already armed, or with its interrupt enabled, is not free; one past the fourth is not either;
 *   - a model of the block (counter at 26 MHz, comparator 3 armed for 100 ms): the match flag is clear before and set
 *     after, between 99 and 101 ms.
 */
#include <stdint.h>
#include <stdio.h>

#include "../drivers/power/exynos/hakios.exynos_mct.h"

static unsigned long checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint32_t seed = 99;

static uint32_t
rnd(void)
{
	seed = seed * 1664525u + 1013904223u;
	return seed >> 8;
}

static void
test_join(void)
{
	uint64_t v = 0, cnt;

	CHECK(mct_cnt_join(1, 5, 1, &v) && v == 0x100000005ull, "plain");
	CHECK(!mct_cnt_join(1, 0xfffffff0u, 2, &v), "carried");
	/* a counter that moves between the three reads, starting close under a carry */
	for (int i = 0; i < 200000; i++) {
		uint64_t before;
		int tries = 0;

		cnt = ((uint64_t)(rnd() % 1000) << 32) | (0xffffff00u + rnd() % 0x200u);
		before = cnt;
		for (;;) {
			uint32_t h1 = (uint32_t)(cnt >> 32), lo, h2;

			cnt += rnd() % 300;
			lo = (uint32_t)cnt;
			cnt += rnd() % 300;
			h2 = (uint32_t)(cnt >> 32);
			tries++;
			if (mct_cnt_join(h1, lo, h2, &v)) {
				break;
			}
		}
		CHECK(v >= before && v <= cnt, "joined %#llx outside %#llx..%#llx", (unsigned long long)v, (unsigned long long)before,
		    (unsigned long long)cnt);
		CHECK(tries <= 3, "%d tries", tries);
	}
}

static void
test_rate(void)
{
	CHECK(mct_cfg_hz(MCT_SRC_HZ, 0) == 26000000, "cfg 0");
	CHECK(mct_cfg_hz(MCT_SRC_HZ, 1) == 13000000, "prescaler 1");
	CHECK(mct_cfg_hz(MCT_SRC_HZ, 0x100) == 13000000, "divider 1");
	CHECK(mct_cfg_hz(MCT_SRC_HZ, 0x401) == 812500, "prescaler 1, divider 4");
	CHECK(mct_cfg_hz(MCT_SRC_HZ, 0x7ff) == mct_cfg_hz(MCT_SRC_HZ, 0x4ff), "a divider past 4");
	CHECK(mct_rate_hz(2600000, 100000000) == 26000000, "100 ms");
	CHECK(mct_rate_hz(26000000ull * 3600, 3600ull * 1000000000) == 26000000, "an hour");
	CHECK(mct_rate_hz(123, 0) == 0, "no time");
	CHECK(mct_rate_hz(UINT64_MAX, 1) != 0, "huge");
	CHECK(mct_rate_ok(26000000, 26000000, MCT_RATE_PPM), "exact");
	CHECK(mct_rate_ok(26000000 + 52000, 26000000, MCT_RATE_PPM), "+2000 ppm");
	CHECK(!mct_rate_ok(26000000 + 52001, 26000000, MCT_RATE_PPM), "over");
	CHECK(mct_rate_ok(26000000 - 52000, 26000000, MCT_RATE_PPM), "-2000 ppm");
	CHECK(!mct_rate_ok(26000000 - 52001, 26000000, MCT_RATE_PPM), "under");
	CHECK(!mct_rate_ok(13000000, 26000000, MCT_RATE_PPM), "half");
	CHECK(!mct_rate_ok(0, 0, MCT_RATE_PPM), "nothing expected");
	CHECK(mct_comp_after(1000, 26000000, 100) == 1000 + 2600000, "100 ms later");
	CHECK(mct_comp_after(UINT64_MAX - 5, 26000000, 100) == UINT64_MAX, "saturates");
	CHECK(mct_comp_after(7, 26000000, 0) == 7, "0 ms");
}

static void
test_tcon(void)
{
	for (int i = 0; i < 100000; i++) {
		uint32_t before = rnd() ^ (rnd() << 8), comp = rnd() % MCT_COMPARATORS, armed = mct_tcon_arm(before, comp);
		uint32_t mine = MCT_G_TCON_COMP_EN(comp) | MCT_G_TCON_COMP_AUTO(comp), after;

		CHECK((armed & MCT_G_TCON_START) != 0, "not started");
		CHECK((armed & MCT_G_TCON_COMP_EN(comp)) != 0, "comparator %u not enabled", comp);
		CHECK((armed & MCT_G_TCON_COMP_AUTO(comp)) == 0, "comparator %u reloads", comp);
		CHECK(((armed ^ before) & ~(mine | MCT_G_TCON_START)) == 0, "other bits changed: %#x from %#x", armed, before);
		after = mct_tcon_disarm(armed, before, comp);
		CHECK(after == before, "disarm: %#x, was %#x", after, before);
		/* something else changed another comparator meanwhile: that change is kept */
		after = mct_tcon_disarm(armed ^ MCT_G_TCON_COMP_EN((comp + 1) % MCT_COMPARATORS), before, comp);
		CHECK(after == (before ^ MCT_G_TCON_COMP_EN((comp + 1) % MCT_COMPARATORS)), "disarm lost another's change");
	}
	CHECK(mct_comp_free(MCT_G_TCON_START, 0, 3), "free");
	CHECK(!mct_comp_free(MCT_G_TCON_COMP_EN(3), 0, 3), "armed");
	CHECK(!mct_comp_free(0, 1u << 3, 3), "interrupt enabled");
	CHECK(mct_comp_free(MCT_G_TCON_COMP_EN(0) | MCT_G_TCON_COMP_AUTO(0), 1, 3), "comparator 0 in use does not take 3");
	CHECK(!mct_comp_free(0, 0, MCT_COMPARATORS), "a fifth comparator");
	CHECK(MCT_G_COMP_L(3) == 0x230 && MCT_G_COMP_U(3) == 0x234 && MCT_G_WSTAT_COMP_L(3) == 0x1000 && MCT_G_WSTAT_COMP_U(3) == 0x2000,
	    "comparator 3's registers");
}

static void
test_model(void)
{
	/* the block: a counter at 26 MHz, comparator 3; the kernel looks every millisecond */
	uint64_t cnt = 0x1fffff000ull, comp, matched_at = 0;
	uint32_t tcon = MCT_G_TCON_START | MCT_G_TCON_COMP_EN(0) | MCT_G_TCON_COMP_AUTO(0), cstat = 0;
	const uint32_t hz = mct_cfg_hz(MCT_SRC_HZ, 0);

	CHECK(mct_comp_free(tcon, 1, MCT_TEST_COMP), "model: comparator 3 not free");
	comp = mct_comp_after(cnt, hz, 100);
	tcon = mct_tcon_arm(tcon, MCT_TEST_COMP);
	for (unsigned ms = 1; ms <= 200; ms++) {
		cnt += hz / 1000;
		if ((tcon & MCT_G_TCON_COMP_EN(MCT_TEST_COMP)) && cnt >= comp) {
			cstat |= 1u << MCT_TEST_COMP;
		}
		if (matched_at == 0 && (cstat & (1u << MCT_TEST_COMP))) {
			matched_at = ms;
		}
	}
	CHECK(matched_at >= 99 && matched_at <= 101, "model: matched at %llu ms", (unsigned long long)matched_at);
}

int
main(void)
{
	test_join();
	test_rate();
	test_tcon();
	test_model();
	printf("exynos-mct: %lu checks, %lu failed\n", checks, failures);
	return failures != 0;
}
