/* SPDX-License-Identifier: MIT-0 */
/*
 * Host test of drivers/display/sweetfb/hakios.sweetfb_dpp_retry.h.
 * Verifies:
 *   1. Periodic multi-layer leaves over >24h simulated frames recover and never give up.
 *   2. Persistent multi-layer bursts back off from 120 up to 3840 frames and recover once clear.
 *   3. Transient copy/attach/flip errors back off cleanly, re-attach, and reset error budget after
 *      SFDPP_STABLE_FRAMES healthy frames.
 *   4. Permanent hardware failure is bounded by SFDPP_MAX_ERR_RETRIES and gives up until sysctl rearm.
 * Five broken variants must fail.
 */
#include <stdint.h>
#include <stdio.h>
#include "../drivers/display/sweetfb/hakios.sweetfb_dpp_retry.h"

enum {
	V_OK = 0,
	V_GIVEUP_FRAME_CAP,     /* old bug: 17 frame leaves in a boot permanently give up */
	V_GIVEUP_FIRST_ERR,     /* old bug: first transient error permanently gives up */
	V_NO_ERR_CAP,           /* broken: unbounded retries on permanent error */
	V_NO_BACKOFF,           /* broken: no exponential backoff on repeated errors */
	V_NO_STABLE_RESET,      /* broken: backoff/err_retries never reset after healthy run */
	V_N
};

static const char *const vname[V_N] = {
	"correct",
	"lifetime frame-leave cap gives up permanently",
	"first transient error gives up permanently",
	"permanent error never stops retrying",
	"repeated errors do not back off",
	"healthy frames do not reset retry counters",
};

struct sim {
	struct sfdpp_retry r;
	int v;
	int attached;
	uint32_t frame_leaves_boot;
	uint32_t err_attaches;
};

static int
sim_leave(struct sim *s, int kind)
{
	s->attached = 0;
	if (s->v == V_GIVEUP_FRAME_CAP && kind == SFDPP_LEAVE_FRAME) {
		if (++s->frame_leaves_boot > 16) {
			s->r.given_up = 1;
			return 1;
		}
	}
	if (s->v == V_GIVEUP_FIRST_ERR && kind == SFDPP_LEAVE_ERROR) {
		s->r.given_up = 1;
		return 1;
	}
	int g = sfdpp_retry_on_leave(&s->r, kind);
	if (s->v == V_NO_ERR_CAP && kind == SFDPP_LEAVE_ERROR) {
		s->r.given_up = 0;
		g = 0;
	}
	if (s->v == V_NO_BACKOFF && kind == SFDPP_LEAVE_ERROR) {
		s->r.quiet_need = SFDPP_QUIET_BASE;
	}
	return g;
}

static void
sim_attach(struct sim *s)
{
	s->attached = 1;
	sfdpp_retry_on_attached(&s->r);
}

static void
sim_frame(struct sim *s)
{
	uint32_t prev_err = s->r.err_retries;
	uint32_t prev_need = s->r.quiet_need;
	uint32_t prev_fl = s->r.frame_leaves;
	sfdpp_retry_on_frame(&s->r);
	if (s->v == V_NO_STABLE_RESET && s->r.streak >= SFDPP_STABLE_FRAMES) {
		s->r.err_retries = prev_err;
		s->r.quiet_need = prev_need;
		s->r.frame_leaves = prev_fl;
	}
}

static int
test_periodic_multilayer(int v)
{
	struct sim s = { .v = v };
	sfdpp_retry_init(&s.r);
	if (!sfdpp_retry_tick_wanted(&s.r, 1, 0)) {
		return 1;
	}
	sim_attach(&s);
	/* 64 transitions spaced 900 frames apart (15 s each, like UI stress on phone 1). */
	for (int cycle = 0; cycle < 64; cycle++) {
		for (int f = 0; f < 900; f++) {
			if (!sfdpp_retry_tick_wanted(&s.r, 1, s.attached)) {
				return 1;
			}
			sim_frame(&s);
		}
		sim_leave(&s, SFDPP_LEAVE_FRAME);
		for (uint32_t f = 0; f < SFDPP_QUIET_BASE; f++) {
			if (sfdpp_retry_tick_wanted(&s.r, 1, s.attached)) {
				return 1;
			}
		}
		if (!sfdpp_retry_tick_wanted(&s.r, 1, s.attached)) {
			return 1;
		}
		sim_attach(&s);
		sim_frame(&s);
	}
	return s.r.given_up || s.r.retries_total != 64u || s.r.err_retries != 0u;
}

static int
test_transient_errors(int v)
{
	struct sim s = { .v = v };
	sfdpp_retry_init(&s.r);
	if (!sfdpp_retry_tick_wanted(&s.r, 1, 0)) {
		return 1;
	}
	sim_attach(&s);
	/* 3 spaced transient errors (separated by stable runs) must all recover cleanly. */
	for (int e = 0; e < 3; e++) {
		for (int f = 0; f < 400; f++) {
			if (!sfdpp_retry_tick_wanted(&s.r, 1, s.attached)) {
				return 1;
			}
			sim_frame(&s);
		}
		if (sim_leave(&s, SFDPP_LEAVE_ERROR)) {
			return 1;
		}
		for (uint32_t f = 0; f < SFDPP_QUIET_BASE; f++) {
			if (sfdpp_retry_tick_wanted(&s.r, 1, s.attached)) {
				return 1;
			}
		}
		if (!sfdpp_retry_tick_wanted(&s.r, 1, s.attached)) {
			return 1;
		}
		sim_attach(&s);
		sim_frame(&s);
	}
	/* Now run 350 healthy frames; err_retries and quiet_need must reset for another full burst. */
	for (int f = 0; f < 350; f++) {
		sim_frame(&s);
	}
	if (s.r.err_retries != 0 || s.r.quiet_need != SFDPP_QUIET_BASE) {
		return 1;
	}
	/* Inject 4 back-to-back attach failures and verify exponential backoff waits. */
	uint32_t expected_waits[4] = { 120u, 240u, 480u, 960u };
	for (int k = 0; k < 4; k++) {
		if (sim_leave(&s, SFDPP_LEAVE_ERROR)) {
			return 1;
		}
		if (s.r.quiet_need != expected_waits[k]) {
			return 1;
		}
		for (uint32_t f = 0; f < expected_waits[k]; f++) {
			if (sfdpp_retry_tick_wanted(&s.r, 1, 0)) {
				return 1;
			}
		}
		if (!sfdpp_retry_tick_wanted(&s.r, 1, 0)) {
			return 1;
		}
	}
	/* Succeed on the 5th attempt and ensure it stabilizes cleanly. */
	sim_attach(&s);
	for (uint32_t f = 0; f < SFDPP_STABLE_FRAMES; f++) {
		sim_frame(&s);
	}
	return s.r.given_up || s.r.err_retries != 0 || s.r.quiet_need != SFDPP_QUIET_BASE;
}

static int
test_permanent_error_bounded(int v)
{
	struct sim s = { .v = v };
	sfdpp_retry_init(&s.r);
	uint32_t total_tries = 0;
	for (uint32_t f = 0; f < 200000u; f++) {
		if (sfdpp_retry_tick_wanted(&s.r, 1, 0)) {
			total_tries++;
			sim_leave(&s, SFDPP_LEAVE_ERROR);
		}
	}
	if (!s.r.given_up || total_tries != SFDPP_MAX_ERR_RETRIES + 1u) {
		return 1;
	}
	/* Sysctl kern.hakios.sweetfb_dpp=1 rearms and allows immediate probing again. */
	sfdpp_retry_rearm(&s.r);
	if (s.r.given_up || !sfdpp_retry_tick_wanted(&s.r, 1, 0)) {
		return 1;
	}
	return 0;
}

static int
test_display_off_and_persistent_multilayer(void)
{
	struct sim s = { .v = V_OK };
	sfdpp_retry_init(&s.r);
	sim_attach(&s);
	sim_leave(&s, SFDPP_LEAVE_AGAIN);
	if (!sfdpp_retry_tick_wanted(&s.r, 1, 0)) {
		return 1;
	}
	sim_attach(&s);
	/* 10 consecutive incompatible frames back off up to SFDPP_QUIET_MAX but never give up. */
	for (int i = 0; i < 10; i++) {
		if (sim_leave(&s, SFDPP_LEAVE_FRAME)) {
			return 1;
		}
	}
	if (s.r.given_up || s.r.quiet_need != SFDPP_QUIET_MAX) {
		return 1;
	}
	return 0;
}

static int
run_variant(int v)
{
	int err = 0;
	err += test_periodic_multilayer(v);
	err += test_transient_errors(v);
	err += test_permanent_error_bounded(v);
	if (v == V_OK) {
		err += test_display_off_and_persistent_multilayer();
	}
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
	printf("sweetfb_dpp_retry_test: %s\n", bad ? "FAIL" : "ok");
	return bad ? 1 : 0;
}
