/* SPDX-License-Identifier: MIT-0 */
/*
 * Host test of drivers/display/sweetfb/hakios.sweetfb_phaselock.h, the vsync tick locked to the panel's refresh. A panel
 * with its own period (16.655 to 16.680 ms) and a flip-taken moment some way from its frame counter's change, a tick on
 * a timer that fires up to 1 ms late, an edge probe woken up to 0.4 ms late, over five simulated minutes per seed with
 * the DECON restarted at a new phase half way (a display off and on). Checked once locked (3 s after a start or restart):
 * every tick fires between `target` and `target` + 1.3 ms after the moment a flip is taken; the measured period is within
 * 1 us of the panel's; no tick interval moves more than the step from the period (plus the timer's own lateness); no
 * two ticks fall in one refresh. Four broken variants must fail: the period never measured, the correction the wrong way
 * round, no limit on a tick's step, no new lock after the DECON restarts.
 * Run by tools/sweetfb-phaselock-test.sh under the address and UB sanitizers.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../drivers/display/sweetfb/hakios.sweetfb_phaselock.h"

static uint64_t rng;
static uint64_t
rnd(uint64_t n)
{
	rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
	return n ? rng % n : 0;
}

enum { V_OK, V_NO_PERIOD, V_WRONG_WAY, V_NO_CLAMP, V_NO_RELOCK, V_N };
static const char *vname[V_N] = { "correct", "period never measured", "correction the wrong way round", "no limit on a tick's step",
	                          "no new lock after the DECON restarts" };

/* the panel: counter edges at t0 + k * period (count base + k); a flip is taken `latch` after the counter's change */
struct panel { uint64_t t0, period; uint32_t base; int64_t latch; };
static uint64_t
panel_edge(const struct panel *p, uint64_t k)
{
	return p->t0 + k * p->period;
}
/* the first edge after t (>= t), and its count */
static uint64_t
panel_next(const struct panel *p, uint64_t t, uint32_t *count)
{
	uint64_t k = t <= p->t0 ? 0 : (t - p->t0 + p->period - 1) / p->period;
	*count = p->base + (uint32_t)k;
	return panel_edge(p, k);
}

/* one seed, one variant: the number of failed checks (and the first one said, when `say`) */
static int
run(uint64_t seed, int v, int say)
{
	rng = seed * 2654435761ULL + 99;
	struct panel pn = { .t0 = 5000000 + rnd(16000000), .period = 16655000 + rnd(25000), .base = 1000 + (uint32_t)rnd(100000),
		            .latch = -8000000 + (int64_t)rnd(16000000) };
	struct spl_state s;
	spl_init(&s);
	const uint64_t END = 300ULL * 1000000000ULL, RESTART = 150ULL * 1000000000ULL;
	uint64_t next = 1000000 + rnd(16666667), interval = SPL_NOMINAL_NS, settle = 3000000000ULL;
	uint64_t last_refresh = 0;
	int restarted = 0, fails = 0, ticks = 0;
	uint64_t pstart = 0, pspin = 0, pwake = 0;
	spl_plan(&s, 0, 0, &pstart, &pspin);
	char why[200] = "";
#define FAIL(...) do { if (!fails) snprintf(why, sizeof(why), __VA_ARGS__); fails++; } while (0)
	while (next < END) {
		/* the DECON restarted at a new phase (display off and on) */
		if (!restarted && next >= RESTART) {
			restarted = 1;
			pn.t0 = next + rnd(16000000);
			pn.base += 777;
			settle = RESTART + 3000000000ULL;
			last_refresh = 0;
		}
		/* edge probes that wake before this tick (each one plans the next, as the kernel's thread call does) */
		while (pwake < next) {
			uint32_t c;
			uint64_t end = pstart + pspin, e = panel_next(&pn, pwake, &c);
			if (restarted && e < pn.t0) {
				e = pn.t0;
				c = pn.base;
			}
			struct spl_state keep = s;
			if (pwake > end) {
				/* (woken after its window: nothing learned) */
			} else if (e <= end) {
				spl_edge(&s, e + rnd(1000), c);
				if (s.latch_n < SPL_LATCH_SAMPLES + 2) {
					spl_latch(&s, (uint64_t)((int64_t)e + pn.latch), e);
				}
			} else {
				spl_miss(&s);
			}
			if (v == V_NO_PERIOD) {
				s.period_ns = SPL_NOMINAL_NS;
			}
			if (v == V_NO_RELOCK && s.relocks != keep.relocks) {
				s = keep;
			}
			uint64_t now = (end > pwake ? (e <= end && pwake <= end ? (e > pwake ? e : pwake) : end) : pwake) + 1000;
			spl_plan(&s, now, s.locked, &pstart, &pspin);
			pwake = (pstart > now ? pstart : now) + rnd(400000);
		}
		/* the tick fires (late by up to 1 ms) */
		uint64_t fire = next + rnd(1000000);
		ticks++;
		if (fire >= settle && s.locked) {
			/* where it fired from the moment a flip is taken before it */
			uint32_t c;
			uint64_t e = panel_next(&pn, fire - pn.period + 1, &c);    /* the counter edge at or before `fire` */
			if (e > fire) {
				e -= pn.period;
			}
			int64_t ph = spl_wrap((int64_t)(fire - e) - pn.latch, pn.period);
			if (ph < 0) {
				ph += (int64_t)pn.period;
			}

			if (ph < SPL_TARGET_NS - 1000 || ph > SPL_TARGET_NS + 1300000) {
				FAIL("tick at %.3f ms after the flip-taken moment (want %.1f..%.1f), %.1f s", ph / 1e6, SPL_TARGET_NS / 1e6,
				    (SPL_TARGET_NS + 1300000) / 1e6, fire / 1e9);
			}
			int64_t dp = (int64_t)s.period_ns - (int64_t)pn.period;
			if (fire >= settle + 7000000000ULL && (dp > 1000 || dp < -1000)) {
				FAIL("period %llu ns, the panel's %llu", (unsigned long long)s.period_ns, (unsigned long long)pn.period);
			}
			/* the refresh this tick's flip goes into: never the one before's */
			uint64_t refresh = (fire - (uint64_t)((int64_t)pn.t0 + pn.latch + (int64_t)pn.period * 4)) / pn.period;
			if (last_refresh != 0 && refresh == last_refresh) {
				FAIL("two ticks in one refresh at %.1f s", fire / 1e9);
			}
			last_refresh = refresh;
		}
		/* the grid's next deadline, corrected */
		uint64_t prev = next;
		next += interval;
		next = spl_tick(&s, next, SPL_TARGET_NS, v == V_NO_CLAMP ? 1000000000LL : SPL_STEP_NS, &interval);
		if (v == V_WRONG_WAY) {
			uint64_t plain = prev + interval;
			next = plain + (plain - next);
		}
		{
			/* (always, a lock and a new lock included: backboardd's display link never sees a jump) */
			int64_t d = (int64_t)(next - prev) - (int64_t)pn.period;
			if (d > SPL_STEP_NS + 30000 || d < -SPL_STEP_NS - 30000) {
				FAIL("a tick interval %.3f ms off the period at %.1f s", d / 1e6, fire / 1e9);
			}
		}
	}
	if (say && fails) {
		printf("  seed %llu (%s): %d failed checks, first: %s\n", (unsigned long long)seed, vname[v], fails, why);
	}
	if (v == V_OK && ticks < 17000) {
		fails++;
	}
	return fails;
}

int
main(int argc, char **argv)
{
	int seeds = argc > 1 ? atoi(argv[1]) : 50, bad = 0;
	for (int v = 0; v < V_N; v++) {
		int failed = 0;
		for (int i = 1; i <= seeds; i++) {
			failed += run((uint64_t)i, v, v == V_OK && failed == 0) != 0;
		}
		if (v == V_OK) {
			printf("%s: %d of %d seeds failed\n", vname[v], failed, seeds);
			bad += failed != 0;
		} else {
			printf("broken variant (%s): %d of %d seeds failed%s\n", vname[v], failed, seeds, failed ? "" : "  <- NOT CAUGHT");
			bad += failed == 0;
		}
	}
	printf("sweetfb_phaselock_test: %s\n", bad ? "FAIL" : "ok");
	return bad != 0;
}
