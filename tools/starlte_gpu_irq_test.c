/* SPDX-License-Identifier: MIT-0 */
/*
 * Host test of drivers/gpu/mali/hakios.starlte_gpu_irq.h under ASan and UBSan.
 * Checks:
 *   1. Timeout-vs-IRQ races (irq_advanced != 0 on THREAD_TIMED_OUT) do not drop IRQ mode.
 *   2. Genuine 16-miss failure transitions to polling and recovers after backoff.
 *   3. Healthy wakes after recovery reset backoff so later transient wedges also recover.
 *   4. Persistent dead IRQ exhausts SGU_IRQ_MAX_RECOVERS with bounded exponential backoff.
 * Four broken variants must fail.
 */
#include <stdint.h>
#include <stdio.h>
#include "../drivers/gpu/mali/hakios.starlte_gpu_irq.h"

enum {
	V_OK = 0,
	V_RACE_COUNTS_AS_MISS,  /* old bug: irq_advanced on timeout triggers LOST */
	V_NO_POLL_RECOVERY,     /* old bug: polling never re-enables IRQ mode */
	V_NO_BACKOFF_CAP,       /* broken: failed recoveries do not cap/stop retrying */
	V_NO_HEALTHY_RESET,     /* broken: backoff stays elevated after healthy recovery */
	V_N
};

static const char *const vname[V_N] = {
	"correct",
	"timeout-vs-IRQ race treated as missed interrupt",
	"polling never recovers to IRQ mode",
	"dead IRQ retries forever without bounding",
	"healthy recovery does not reset backoff budget",
};

static int
sim_wait(struct sgu_irq_state *s, int v, int woke, int irq_adv, int pend, uint64_t now_ns)
{
	if (v == V_RACE_COUNTS_AS_MISS) {
		irq_adv = 0;
	}
	uint64_t prev_backoff = s->backoff_ns;
	uint32_t prev_err = s->err_recovers;
	int out = sgu_irq_on_wait(s, woke, irq_adv, pend, now_ns);
	if (v == V_NO_BACKOFF_CAP && out == SGU_WAIT_LOST) {
		s->given_up = 0;
	}
	if (v == V_NO_HEALTHY_RESET && (woke || irq_adv)) {
		s->backoff_ns = prev_backoff;
		s->err_recovers = prev_err;
	}
	return out;
}

static int
sim_poll(struct sgu_irq_state *s, int v, uint64_t now_ns)
{
	if (v == V_NO_POLL_RECOVERY) {
		return 0;
	}
	return sgu_irq_should_recover(s, now_ns);
}

static int
test_timeout_race_stays_irq(int v)
{
	struct sgu_irq_state s;
	sgu_irq_state_init(&s, 1);
	uint64_t t = 1000000000ULL;
	/* Reproduce the 16-interrupt timeout race from n6-p1 at 09:10:21Z plus spurious miss in between. */
	for (int i = 0; i < 40; i++) {
		int out = sim_wait(&s, v, 0, 1, 1, t);
		if (out != SGU_WAIT_IRQ || !s.live) {
			return 1;
		}
		if ((i % 4) == 0) {
			/* Simulate a chain that missed before disarm; race on next must reset missed_run. */
			sim_wait(&s, v, 0, 0, 1, t);
		}
		t += 10000000ULL;
	}
	return !s.live || s.missed_run != 0;
}

static int
test_recovery_after_transient_loss(int v)
{
	struct sgu_irq_state s;
	sgu_irq_state_init(&s, 1);
	uint64_t t = 1000000000ULL;
	/* Drive 16 real misses so IRQ falls back to polling. */
	for (uint32_t i = 0; i < SGU_IRQ_MISS_LIMIT; i++) {
		int out = sim_wait(&s, v, 0, 0, 1, t);
		if (i + 1u < SGU_IRQ_MISS_LIMIT && out != SGU_WAIT_MISSED) {
			return 1;
		}
		if (i + 1u == SGU_IRQ_MISS_LIMIT && out != SGU_WAIT_LOST) {
			return 1;
		}
		t += 2000000ULL;
	}
	if (s.live) {
		return 1;
	}
	/* Before cooldown elapses, must stay polling. */
	if (sim_poll(&s, v, s.fallback_ns + SGU_IRQ_RECOVER_BASE_NS - 1ULL)) {
		return 1;
	}
	/* At cooldown, must re-arm IRQ mode. */
	t = s.fallback_ns + SGU_IRQ_RECOVER_BASE_NS;
	if (!sim_poll(&s, v, t) || !s.live) {
		return 1;
	}
	/* One failed probe doubles backoff on next fallback, then succeeds and stabilizes. */
	for (uint32_t i = 0; i < SGU_IRQ_MISS_LIMIT; i++) {
		sim_wait(&s, v, 0, 0, 1, t);
	}
	if (s.live || s.backoff_ns != SGU_IRQ_RECOVER_BASE_NS * 2ULL) {
		return 1;
	}
	t += s.backoff_ns;
	if (!sim_poll(&s, v, t) || !s.live) {
		return 1;
	}
	for (uint32_t i = 0; i < SGU_IRQ_STABLE_WAKES; i++) {
		if (sim_wait(&s, v, 1, 1, 1, t) != SGU_WAIT_IRQ) {
			return 1;
		}
	}
	return s.backoff_ns != SGU_IRQ_RECOVER_BASE_NS || s.err_recovers != 0 || s.given_up;
}

static int
test_permanent_dead_irq_bounded(int v)
{
	struct sgu_irq_state s;
	sgu_irq_state_init(&s, 1);
	uint64_t t = 1000000000ULL;
	uint32_t probes = 0;
	for (int sec = 0; sec < 1000; sec++) {
		t += 1000000000ULL;
		if (sim_poll(&s, v, t)) {
			probes++;
		}
		if (s.live) {
			for (uint32_t i = 0; i < SGU_IRQ_MISS_LIMIT; i++) {
				sim_wait(&s, v, 0, 0, 1, t);
			}
		}
	}
	if (v == V_NO_POLL_RECOVERY) {
		return 0; /* covered by test_recovery_after_transient_loss */
	}
	return !s.given_up || probes != SGU_IRQ_MAX_RECOVERS + 1u;
}

static int
run_variant(int v)
{
	int err = 0;
	err += test_timeout_race_stays_irq(v);
	err += test_recovery_after_transient_loss(v);
	err += test_permanent_dead_irq_bounded(v);
	return err;
}

int
main(void)
{
	int bad = 0;
	for (int v = 0; v < V_N; v++) {
		int err = run_variant(v);
		printf("%s: %s (failures %d)\n", vname[v], err ? "FAIL" : "ok", err);
		if (v == V_OK && err != 0) {
			bad = 1;
		}
		if (v != V_OK && err == 0) {
			bad = 1;
		}
	}
	printf("starlte_gpu_irq_test: %s\n", bad ? "FAIL" : "ok");
	return bad ? 1 : 0;
}
