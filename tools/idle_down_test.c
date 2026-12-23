// SPDX-License-Identifier: MIT-0
/*
 * Switching idle cores off (drivers/power/idle): the rules by themselves with both phones' tables, then the rules on a made-up
 * phone. Its firmware is modelled on PSCI's text (Arm DEN 0022): it takes one format of power_state, a core that is off loses its
 * timer, and comes back a leave latency after an interrupt. The kernel's side of it, which is sweet_c2.c in the XNU fork, is
 * played here in its order: decide, ask core 0 to keep the timer, call, come back. tools/idle-down-test.sh.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.idle_exynos9810.h"
#include "hakios.idle_lga.h"
#include "hakios.lga_idle_guard.h"

static unsigned checks, failed;
#define CHECK(c, ...) do { \
	checks++; \
	if (!(c)) { \
		failed++; \
		printf("idle_down_test:%d: ", __LINE__); \
		printf(__VA_ARGS__); \
		printf("\n"); \
	} \
} while (0)

#define MARGIN_US 100           /* sweet_c2.c's C2_MARGIN_US */

/* the numbers of the two device trees, written down a second time */
static void
table_tests(void)
{
	static const uint32_t lga[3][3] = { { 132, 296, 3610 }, { 130, 274, 2720 }, { 110, 413, 3950 } };
	static const uint32_t s9[2][3] = { { 70, 160, 2000 }, { 235, 220, 3500 } };
	static const uint32_t lga_kind[8] = { 0, 0, 1, 1, 1, 1, 1, 2 };
	const struct idle_down_soc *both[2] = { &idle_lga, &idle_exynos9810 };

	CHECK(idle_lga.power_state == 0x40000003 && idle_lga.extended, "the Pixel's state");
	CHECK(idle_exynos9810.power_state == 0x10000 && !idle_exynos9810.extended, "the S9's state");
	CHECK(idle_lga.nkinds == 3 && idle_exynos9810.nkinds == 2, "how many kinds");
	for (int k = 0; k < 3; k++) {
		const struct idle_down_kind *i = &idle_lga.kinds[k];
		CHECK(i->enter_us == lga[k][0] && i->leave_us == lga[k][1] && i->stay_us == lga[k][2], "the Pixel's kind %d", k);
	}
	for (int k = 0; k < 2; k++) {
		const struct idle_down_kind *i = &idle_exynos9810.kinds[k];
		CHECK(i->enter_us == s9[k][0] && i->leave_us == s9[k][1] && i->stay_us == s9[k][2], "the S9's kind %d", k);
	}
	for (int s = 0; s < 2; s++) {
		for (uint32_t k = 0; k < both[s]->nkinds; k++) {
			const struct idle_down_kind *i = &both[s]->kinds[k];
			CHECK(i->name != NULL && i->stay_us > i->enter_us + i->leave_us + MARGIN_US,
			    "kind %u stays off shorter than it takes to go and come back", k);
		}
	}
	for (uint32_t c = 0; c < 8; c++) {
		/* the kernel's number does not matter on the Pixel (bootcpu= changes it), the chip's does not on the S9 */
		CHECK(idle_lga.kind_of(7 - c, c << 8) == lga_kind[c], "the Pixel's core %u", c);
		CHECK(idle_lga.kind_of(0, c) == lga_kind[c], "QEMU's core %u", c);
		CHECK(idle_exynos9810.kind_of(c, c < 4 ? c << 8 : 0x10100 + c - 4) == (c < 4 ? 0u : 1u), "the S9's core %u", c);
	}
	CHECK(idle_lga.tries != 0 && idle_lga.tries <= 1000, "the Pixel has no limit on tries");
	CHECK(idle_exynos9810.tries == 0, "the S9's sweetc2max= is 0 by default");
}

static void
refuse_tests(void)
{
	struct idle_down_soc bad = idle_lga;

	/* the Pixel: 1.0 and later with the extended format, nothing else */
	CHECK(idle_down_refuse(&idle_lga, 0x10000, 2) == NULL, "PSCI 1.0, extended");
	CHECK(idle_down_refuse(&idle_lga, 0x10001, 3) == NULL, "PSCI 1.1, extended, OS-initiated too");
	CHECK(idle_down_refuse(&idle_lga, 0x10001, 0) != NULL, "the original format (QEMU's) taken for the extended");
	CHECK(idle_down_refuse(&idle_lga, 0x10001, 1) != NULL, "OS-initiated taken for extended");
	CHECK(idle_down_refuse(&idle_lga, 0x10001, -1) != NULL, "no CPU_SUSPEND");
	CHECK(idle_down_refuse(&idle_lga, 2, 0) != NULL, "PSCI 0.2 has no extended format");
	CHECK(idle_down_refuse(&idle_lga, -1, 0) != NULL, "PSCI 0.1 has no extended format");
	CHECK(idle_down_refuse(&idle_lga, 1, 2) != NULL && idle_down_refuse(&idle_lga, -2, 2) != NULL, "not a version");
	/* the S9: PSCI 0.1 answers no version, its features are not asked */
	CHECK(idle_down_refuse(&idle_exynos9810, -1, 0) == NULL, "the S9's firmware");
	CHECK(idle_down_refuse(&idle_exynos9810, 2, 0) == NULL, "PSCI 0.2");
	CHECK(idle_down_refuse(&idle_exynos9810, 0x10001, 0) == NULL, "PSCI 1.1, original");
	CHECK(idle_down_refuse(&idle_exynos9810, 0x10001, 2) != NULL, "the extended format taken for the original");
	CHECK(idle_down_refuse(&idle_exynos9810, 0x10001, -1) != NULL, "no CPU_SUSPEND");
	CHECK(idle_down_refuse(&idle_exynos9810, 1, 0) != NULL && idle_down_refuse(&idle_exynos9810, 0, 0) != NULL, "not a version");
	/* a state that only waits must not be called with an entry point nobody comes to */
	bad.power_state = 0x00000003;
	CHECK(idle_down_refuse(&bad, 0x10001, 2) != NULL, "a standby state");
	bad.power_state = 0x00010000;
	CHECK(idle_down_refuse(&bad, 0x10001, 2) != NULL, "bit 16 is not the extended format's");
}

static void
mask_tests(void)
{
	static const uint8_t s9[8] = { 0, 0, 0, 0, 1, 1, 1, 1 }, lga[8] = { 0, 0, 1, 1, 1, 1, 1, 2 };
	static const uint8_t big_first[8] = { 2, 0, 0, 1, 1, 1, 1, 1 };         /* bootcpu=7 */

	CHECK(idle_down_mask(0, lga, 8) == 0 && idle_down_mask(3, lga, 8) == 0, "a mode that is none");
	CHECK(idle_down_mask(1, s9, 8) == 0x0e && idle_down_mask(2, s9, 8) == 0xfe, "the S9's masks");
	CHECK(idle_down_mask(1, lga, 8) == 0x02 && idle_down_mask(2, lga, 8) == 0xfe, "the Pixel's masks");
	CHECK(idle_down_mask(1, big_first, 8) == 0x06 && idle_down_mask(2, big_first, 8) == 0xfe, "started on the big core");
	CHECK(idle_down_mask(2, lga, 2) == 0x02 && idle_down_mask(2, lga, 1) == 0 && idle_down_mask(2, lga, 0) == 0, "fewer cores");
}

static void
decide_tests(void)
{
	const struct idle_down_ask good = { .has_timer = true, .times = 4, .tries = 5, .now = 1000, .next = 50, .last_idle = 50,
		                            .stay = 50, .not_before = 1000 };
	struct idle_down_ask a = good;

	CHECK(idle_down_decide(&a) == IDLE_DOWN_OFF, "a core at every limit goes off");
	a.held = true;
	CHECK(idle_down_decide(&a) == IDLE_DOWN_HELD, "held");
	a = good; a.times = 5;
	CHECK(idle_down_decide(&a) == IDLE_DOWN_LIMIT, "its last try");
	a.tries = 0; a.times = UINT64_MAX;
	CHECK(idle_down_decide(&a) == IDLE_DOWN_OFF, "no limit");
	a = good; a.only_without = true;
	CHECK(idle_down_decide(&a) == IDLE_DOWN_TIMED, "a timer, and only without was asked");
	a.has_timer = false; a.next = IDLE_DOWN_NEVER;
	CHECK(idle_down_decide(&a) == IDLE_DOWN_OFF, "no timer");
	a = good; a.next = 49;
	CHECK(idle_down_decide(&a) == IDLE_DOWN_SHORT, "a near timer");
	a.last_idle = 0;
	CHECK(idle_down_decide(&a) == IDLE_DOWN_SHORT, "a near timer counts before the history");
	a = good; a.last_idle = 49;
	CHECK(idle_down_decide(&a) == IDLE_DOWN_HISTORY, "a short idle before");
	a.last_idle = IDLE_DOWN_NEVER;
	CHECK(idle_down_decide(&a) == IDLE_DOWN_OFF, "without the history");
	a = good; a.not_before = 1001;
	CHECK(idle_down_decide(&a) == IDLE_DOWN_BACKOFF, "refused a moment ago");

	CHECK(idle_down_wake_at(1000, 5000, 400) == 4600, "woken a lead before");
	CHECK(idle_down_wake_at(1000, 1400, 400) == 1000 && idle_down_wake_at(1000, 1100, 400) == 1000, "a timer nearer than the lead");
	CHECK(idle_down_wake_at(1000, 900, 400) == 1000 && idle_down_wake_at(1000, 0, 400) == 1000, "a timer that is past");
}

/* ---- the made-up phone, in microseconds ---- */

struct core {
	uint8_t kind;
	bool off;
	uint64_t due, back_at, wake_at, idle_from, last_idle, times;
	uint64_t next_idle;             /* when its work is done and it idles again */
	uint64_t refused_until;
	uint64_t most_late;
};
struct phone {
	const struct idle_down_soc *soc;
	bool fw_extended;
	uint32_t refuse_every;          /* the firmware refuses each n-th call */
	uint32_t ncores, calls, reached;
	struct core c[8];
};

/* PSCI CPU_SUSPEND: 0, the core is off; -2, INVALID_PARAMETERS; -3, DENIED */
static int
firmware(struct phone *p, uint32_t cpu, uint32_t state)
{
	p->calls++;
	if (state != (p->fw_extended ? 0x40000003u : 0x10000u)) {
		return -2;
	}
	if (p->refuse_every != 0 && p->calls % p->refuse_every == 0) {
		return -3;
	}
	p->c[cpu].off = true;
	p->reached++;
	return 0;
}

static void
run_phone(const char *what, struct phone *p, uint32_t mask, uint64_t tries, uint64_t until, bool expect_off)
{
	uint64_t off_us = 0;

	for (uint32_t i = 0; i < p->ncores; i++) {
		p->c[i].next_idle = (uint64_t)(rand() % 5000);
		p->c[i].idle_from = 0;
	}
	for (uint64_t now = 0; now < until; now++) {
		for (uint32_t i = 0; i < p->ncores; i++) {
			struct core *c = &p->c[i];
			const struct idle_down_kind *k = &p->soc->kinds[c->kind];

			if (c->next_idle == now) {      /* it idles: its next timer is somewhere in the next 30 ms */
				c->next_idle = 0;
				c->idle_from = now;
				c->due = now + 1 + (uint64_t)(rand() % (rand() % 3 == 0 ? 30000 : 4000));
				c->wake_at = c->back_at = 0;
				struct idle_down_ask a = {
					.has_timer = true, .times = c->times, .tries = tries, .now = now, .next = c->due - now,
					.last_idle = c->last_idle, .stay = k->stay_us, .not_before = c->refused_until,
				};
				if ((mask & 1u << i) != 0 && idle_down_decide(&a) == IDLE_DOWN_OFF) {
					CHECK(i != 0, "%s: core 0 was switched off", what);
					CHECK(c->due - now >= k->stay_us, "%s: off for %llu us only", what,
					    (unsigned long long)(c->due - now));
					c->wake_at = idle_down_wake_at(now, c->due, k->leave_us + MARGIN_US);
					c->times++;
					if (firmware(p, i, p->soc->power_state) != 0) {
						c->refused_until = now + 10000;
					}
				}
			}
			if (c->idle_from == 0 || c->next_idle != 0) {
				continue;       /* busy */
			}
			/* core 0's wake-up, which it is there to send; the core runs a leave latency later */
			if (c->off && c->back_at == 0 && now >= c->wake_at) {
				CHECK(!p->c[0].off, "%s: nobody is left to wake core %u", what, i);
				CHECK(now - c->idle_from >= k->enter_us, "%s: woken on its way down", what);
				c->back_at = now + k->leave_us;
			}
			if (c->off && c->back_at != 0 && now == c->back_at) {
				c->off = false;
				off_us += now - c->idle_from;
			}
			if (!c->off && now >= c->due) {
				uint64_t late = now - c->due;
				c->most_late = late > c->most_late ? late : c->most_late;
				c->last_idle = now - c->idle_from;
				c->next_idle = now + 1 + (uint64_t)(rand() % 3000);
			}
		}
	}
	for (uint32_t i = 0; i < p->ncores; i++) {
		CHECK(p->c[i].most_late == 0, "%s: core %u's timer was %llu us late", what, i, (unsigned long long)p->c[i].most_late);
		CHECK(tries == 0 || p->c[i].times <= tries, "%s: core %u was switched off %llu times", what, i,
		    (unsigned long long)p->c[i].times);
		CHECK((mask >> i & 1) != 0 || p->c[i].times == 0, "%s: core %u is not in the mask", what, i);
		CHECK((mask >> i & 1) == 0 || !expect_off || p->c[i].times > 0, "%s: core %u was never switched off", what, i);
	}
	CHECK(expect_off == (off_us > 0), "%s: off for %llu us", what, (unsigned long long)off_us);
}

static void
phone_tests(void)
{
	const struct idle_down_soc *soc[2] = { &idle_exynos9810, &idle_lga };

	for (int s = 0; s < 2; s++) {
		for (unsigned seed = 1; seed <= 6; seed++) {
			struct phone p = { .soc = soc[s], .fw_extended = s == 1, .ncores = 8, .refuse_every = seed == 6 ? 5 : 0 };
			uint8_t kinds[8];
			char what[40];

			srand(seed);
			for (uint32_t i = 0; i < 8; i++) {
				/* an odd run starts on the chip's last core */
				uint32_t core = seed % 2 != 0 ? 7 - i : i;
				kinds[i] = p.c[i].kind = (uint8_t)soc[s]->kind_of(i, core << 8);
			}
			snprintf(what, sizeof(what), "%s, run %u", s == 0 ? "S9" : "Pixel", seed);
			run_phone(what, &p, idle_down_mask(seed % 3 == 0 ? 1 : 2, kinds, 8), seed == 4 ? 3 : soc[s]->tries, 2000000, true);
		}
	}
	/* a firmware that reads the number differently refuses every call: nothing goes off, and nothing is late for it */
	struct phone p = { .soc = &idle_lga, .fw_extended = false, .ncores = 8 };
	for (uint32_t i = 0; i < 8; i++) {
		p.c[i].kind = (uint8_t)idle_lga_kind(i, i << 8);
	}
	run_phone("the wrong format", &p, 0xfe, 100, 1000000, false);
	CHECK(p.calls > 0 && p.reached == 0, "the wrong format: %u calls, %u taken", p.calls, p.reached);
}

/* the Pixel's guard: nothing but a fork with the rules and a shim that says what it does */
static void
guard_tests(void)
{
	static const uint64_t no[] = { 0, 1, 0x5346, 0x53460000, 0x53460002, 0x5346fffe, 0x53430001, 0xffffffff, ~0ull, 0xC6005346, 0x153460001ull,
		                       0x100005346ull, (uint64_t)-2 };

	for (unsigned i = 0; i < sizeof(no) / sizeof(no[0]); i++) {
		const char *why = lga_idle_guard(true, no[i]);
		CHECK(why != NULL && strstr(why, "boot shim") != NULL, "a shim that answers %llx", (unsigned long long)no[i]);
		why = lga_idle_guard(false, no[i]);
		CHECK(why != NULL && strstr(why, "XNU fork") != NULL, "neither, a shim that answers %llx", (unsigned long long)no[i]);
	}
	const char *why = lga_idle_guard(false, 0x53460001);
	CHECK(why != NULL && strstr(why, "XNU fork") != NULL, "a fork without the rules");
	CHECK(lga_idle_guard(true, 0x53460001) == NULL, "both there");
	CHECK(lga_idle_guard(true, 0x53460003) == NULL, "both there, and a shim that can more");
	/* a fast call, 64 bit, of the vendor's hypervisor, and not the shim's other one */
	CHECK(LGA_SHIM_FEATURES >> 16 == 0xC600 && LGA_SHIM_FEATURES != 0xC6005343, "the shim's number");
}

int
main(void)
{
	guard_tests();
	table_tests();
	refuse_tests();
	mask_tests();
	decide_tests();
	phone_tests();
	printf("idle_down_test: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
