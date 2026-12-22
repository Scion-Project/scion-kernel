/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/sweetbl_policy_test.c: drivers/display/sweetfb/hakios.sweetbl_policy.h on a host (tools/sweetbl-policy-test.sh).
 * What CoreBrightness is given (the calibration, the nits table), when iOS's display off is honoured, and when the
 * backlight service withdraws itself, checked against fixed cases and a model of phone 2's boots, locks and crash loops.
 * Exit 0 when every rule holds; the script also builds broken copies of the header and wants each to fail.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../drivers/display/sweetfb/hakios.sweetbl_policy.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
	fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)
#define S 1000000000ULL

static uint64_t rng = 88172645463325252ULL;
static uint64_t
rnd(uint64_t n)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return rng % n;
}

static const struct sbl_cal_entry *
cal(const char *k)
{
	for (size_t i = 0; i < SBL_CAL_N; i++) {
		if (!strcmp(sbl_calibration[i].key, k)) {
			return &sbl_calibration[i];
		}
	}
	return NULL;
}

static void
test_calibration(void)
{
	static const char *keys[] = { "lMaxProduct", "lMidProduct", "lMinProduct", "lMaxPanel", "lMidPanel", "lMinPanel" };
	for (int i = 0; i < 6; i++) {
		CHECK(cal(keys[i]) != NULL, "calibration has no %s (CoreBrightness then has no backlight calibration)", keys[i]);
	}
	CHECK(SBL_CAL_N == 6, "calibration has %zu entries", (size_t)SBL_CAL_N);
	if (!cal("lMinProduct") || !cal("lMaxPanel")) {
		return;
	}
	CHECK(cal("lMinProduct")->fixed > 0, "lMinProduct is 0");
	CHECK(cal("lMinProduct")->fixed < cal("lMidProduct")->fixed && cal("lMidProduct")->fixed < cal("lMaxProduct")->fixed,
	    "product min < mid < max");
	CHECK(cal("lMinPanel")->fixed < cal("lMidPanel")->fixed && cal("lMidPanel")->fixed < cal("lMaxPanel")->fixed,
	    "panel min < mid < max");
	CHECK(cal("lMaxProduct")->fixed == (uint32_t)SBL_NITS_MAX << 16 && cal("lMinProduct")->fixed == 2u << 16, "16.16: %u %u",
	    cal("lMaxProduct")->fixed, cal("lMinProduct")->fixed);
}

static void
test_nits(void)
{
	CHECK(sbl_nits_of(0) == 0, "0 is nothing to do");
	CHECK(sbl_nits_of(1) == SBL_NITS_MIN && sbl_nits_of(SBL_FIX(1)) == SBL_NITS_MIN, "the bottom of the range");
	CHECK(sbl_nits_of(32573024) == 497, "497.03 nits (a value iOS 27.3 set): %u", sbl_nits_of(32573024));
	CHECK(sbl_nits_of(SBL_FIX(5000)) == SBL_NITS_MAX && sbl_nits_of(~0ULL >> 1) == SBL_NITS_MAX, "the top of the range");
}

static void
test_table(void)
{
	const uint32_t *t = sbl_marketing_table;
	CHECK(SBL_TABLE_N >= 2, "the nits table needs 2 points at least");
	CHECK(sizeof(sbl_marketing_table) == SBL_TABLE_N * 4, "the nits table is not SBL_TABLE_N 32-bit values");
	CHECK(t[0] == SBL_FIX(SBL_NITS_MIN), "first point %u, want %u", t[0], SBL_FIX(SBL_NITS_MIN));
	CHECK(t[SBL_TABLE_N - 1] == SBL_FIX(SBL_NITS_MAX), "last point %u, want %u", t[SBL_TABLE_N - 1], SBL_FIX(SBL_NITS_MAX));
	for (int i = 1; i < SBL_TABLE_N; i++) {
		CHECK(t[i] > t[i - 1], "nits table not rising at %d: %u after %u", i, t[i], t[i - 1]);
	}
	for (int i = 0; i < SBL_TABLE_N; i++) {
		double want = SBL_NITS_MIN + (SBL_NITS_MAX - SBL_NITS_MIN) * pow((double)i / (SBL_TABLE_N - 1), 2.2);
		CHECK(fabs(t[i] / 65536.0 - want) < 0.001, "point %d: %.4f nits, want %.4f", i, t[i] / 65536.0, want);
	}
}

static void
test_off_fixed(void)
{
	uint64_t t0 = 100 * S;
	CHECK(!sbl_off_allowed(t0, 0, 0), "off with no press and no display on");
	CHECK(sbl_off_allowed(t0 + 1 * S, t0, 0), "off 1 s after a press refused (the user's lock)");
	CHECK(sbl_off_allowed(t0 + 3 * S, t0, 0), "off 3 s after a press refused");
	CHECK(!sbl_off_allowed(t0 + 3 * S + 1, t0, 0), "off just over 3 s after a press, no settle, honoured");
	CHECK(!sbl_off_allowed(t0 - 1, t0, 0), "off before the press honoured");
	CHECK(!sbl_off_allowed(t0 + 13 * S, 0, t0), "boot's own off at +13 s honoured (blanks the phone being looked at)");
	CHECK(!sbl_off_allowed(t0 + 30 * S - 1, 0, t0), "off before 30 s honoured");
	CHECK(sbl_off_allowed(t0 + 30 * S, 0, t0), "auto-lock after 30 s refused");
	CHECK(sbl_off_allowed(t0 + 3600 * S, 0, t0), "auto-lock after an hour refused");
	CHECK(!sbl_off_allowed(t0, 0, t0 + S), "off before the first on honoured");
}

/* a model of phone 2: boots (on, off 10-15 s later, on 6 s later), the user's locks by Power, auto-locks */
static void
test_off_model(int seeds)
{
	for (int s = 0; s < seeds; s++) {
		uint64_t now = (5 + rnd(30)) * S, first = now, press = 0;
		/* the boot dance: never a press, off at +10..15 s */
		uint64_t off = first + (10 + rnd(6)) * S + rnd(S);
		CHECK(!sbl_off_allowed(off, press, first), "seed %d: the boot's own off at +%llu ms blanked the phone", s,
		    (unsigned long long)((off - first) / 1000000));
		now = off + 6 * S;
		for (int c = 0; c < 60; c++) {
			now += (1 + rnd(120)) * S;
			if (rnd(4)) {
				/* a Power press, the off comes 0.2-2.5 s later */
				press = now;
				uint64_t o = now + 200000000ULL + rnd(2300000000ULL);
				CHECK(sbl_off_allowed(o, press, first), "seed %d cycle %d: a Power lock left the panel lit", s, c);
				now = o + (2 + rnd(30)) * S;
			} else {
				/* auto-lock, long after the boot */
				uint64_t o = now + 30 * S;
				CHECK(sbl_off_allowed(o, press, first) == (press && o - press <= SBL_OFF_PRESS_NS) ||
				    o - first >= SBL_OFF_SETTLE_NS, "seed %d cycle %d: auto-lock", s, c);
				CHECK(sbl_off_allowed(o, press, first), "seed %d cycle %d: auto-lock left the panel lit", s, c);
				now = o + S;
			}
		}
	}
}

static void
test_revert_fixed(void)
{
	struct sbl_revert r = { 0, 0, 0 };
	CHECK(!sbl_client_gone(&r, 101, 5 * S, 1), "one crash withdrew");
	CHECK(sbl_client_gone(&r, 102, 5 * S, 1), "two crashes in a row did not withdraw");
	CHECK(r.withdrawn, "not withdrawn");
	CHECK(!sbl_client_gone(&r, 103, 5 * S, 1), "withdrew twice");
	struct sbl_revert q = { 0, 0, 0 };
	CHECK(!sbl_client_gone(&q, 104, 5 * S, 1), "one crash withdrew");
	CHECK(!sbl_client_gone(&q, 105, 3 * 3600 * S, 1), "a long life withdrew");
	CHECK(!sbl_client_gone(&q, 106, 5 * S, 1), "a crash after a long life withdrew (the count must start again)");
	CHECK(sbl_client_gone(&q, 107, 1 * S, 1), "two crashes after a long life did not withdraw");
	struct sbl_revert u = { 0, 0, 0 };
	for (int i = 0; i < 10; i++) {
		CHECK(!sbl_client_gone(&u, 108, S, 0), "withdrew a service that is not published");
	}
	CHECK(u.short_deaths == 0, "counted deaths with no service");
	struct sbl_revert m = { 0, 0, 0 };
	for (int c = 0; c < 3; c++) {
		CHECK(!sbl_client_gone(&m, 200, 5 * S, 1), "one backboardd with three clients withdrew (client %d)", c);
	}
	CHECK(m.short_deaths == 1, "one backboardd's three clients counted %u times", m.short_deaths);
	CHECK(sbl_client_gone(&m, 201, 5 * S, 1), "a second process's crash did not withdraw");
	struct sbl_revert b = { 0, 0, 0 };
	CHECK(!sbl_client_gone(&b, 109, SBL_REVERT_LIFE_NS, 1) && !sbl_client_gone(&b, 110, SBL_REVERT_LIFE_NS, 1),
	    "a life of exactly %llu s counted as a crash", (unsigned long long)(SBL_REVERT_LIFE_NS / S));
}

/* resprings and crash loops: withdrawn exactly when CoreBrightness crashes backboardd twice in a row early */
static void
test_revert_model(int seeds)
{
	for (int s = 0; s < seeds; s++) {
		struct sbl_revert r = { 0, 0, 0 };
		int run = 0, want = 0;
		for (int i = 0; i < 40 && !r.withdrawn; i++) {
			uint64_t life = rnd(3) ? (120 + rnd(100000)) * S : (1 + rnd(119)) * S;
			run = life < SBL_REVERT_LIFE_NS ? run + 1 : 0;
			want = run >= SBL_REVERT_DEATHS;
			/* backboardd's three framebuffer clients go together: one death */
			int got = 0;
			for (int c = 0; c < 3; c++) {
				got |= sbl_client_gone(&r, 1000 + i, life + c * 1000000ULL, 1);
			}
			CHECK(got == want, "seed %d death %d (lived %llu s, %d short in a row): withdraw %d, want %d", s, i,
			    (unsigned long long)(life / S), run, got, want);
		}
	}
}

/* locks with the display off honoured, each followed by powerd's idle sleep: never entered unless sweetsleep is set */
static void
test_sleep(int seeds)
{
	CHECK(sbl_sleep_disabled(0), "system sleep allowed with no sweetsleep (SweetCPU panics at the first idle sleep)");
	CHECK(!sbl_sleep_disabled(1), "sweetsleep=1 still disables sleep (nobody could try suspend)");
	for (int s = 0; s < seeds; s++) {
		uint64_t first = (5 + rnd(30)) * S, now = first + 60 * S;
		int slept = 0;
		for (int c = 0; c < 40; c++) {
			now += (1 + rnd(120)) * S;
			uint64_t off = now + 300000000ULL;
			if (sbl_off_allowed(off, now, first) && !sbl_sleep_disabled(0)) {
				slept++;        /* powerd's idle sleep 9 s after the display went off: a panic on this kernel */
			}
			now = off + 9 * S;
		}
		CHECK(slept == 0, "seed %d: %d idle sleeps entered (each one a panic into TWRP)", s, slept);
	}
}

int
main(int argc, char **argv)
{
	int seeds = argc > 1 ? atoi(argv[1]) : 300;
	test_calibration();
	test_nits();
	test_table();
	test_off_fixed();
	test_off_model(seeds);
	test_revert_fixed();
	test_revert_model(seeds);
	test_sleep(seeds);
	if (fails) {
		fprintf(stderr, "sweetbl_policy_test: %d failure(s)\n", fails);
		return 1;
	}
	printf("sweetbl_policy_test: calibration, nits table, display off, system sleep and withdraw rules hold (%d seeds)\n", seeds);
	return 0;
}
