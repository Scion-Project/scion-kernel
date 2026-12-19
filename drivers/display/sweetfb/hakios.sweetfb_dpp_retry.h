/* SPDX-License-Identifier: MIT-0 */
/*
 * Retry and backoff rules for sweetfb_dpp (VGF0 scanout attach/flip in AppleCLCD).
 * Plain C over frame counts, no kernel: iokit/Kernel/arm/SweetFramebuffer.cpp includes it,
 * and tools/sweetfb_dpp_retry_test.c tests it on a host.
 *
 * Frame-shape leaves (multi-layer or non-matching surface size) are normal UI composition
 * rather than hardware errors: wait with bounded exponential backoff and reset backoff after
 * SFDPP_STABLE_FRAMES healthy frames instead of giving up for the rest of the boot.
 * Transient errors (GPU copy, VGF0 attach, DECON flip) use bounded retries with backoff and
 * give up only after consecutive failures exceed SFDPP_MAX_ERR_RETRIES without stabilizing.
 */
#ifndef HAKIOS_SWEETFB_DPP_RETRY_H
#define HAKIOS_SWEETFB_DPP_RETRY_H

#include <stdint.h>

#define SFDPP_QUIET_BASE        120u    /* ~2 s at 60 Hz before first re-attach after a leave */
#define SFDPP_QUIET_MAX         3840u   /* ~64 s backoff ceiling */
#define SFDPP_STABLE_FRAMES     300u    /* ~5 s of healthy DPP frames resets consecutive backoff */
#define SFDPP_MAX_ERR_RETRIES   8u      /* consecutive errors before permanently giving up */

enum {
	SFDPP_LEAVE_FRAME = 0,          /* multi-layer or non-matching surface shape */
	SFDPP_LEAVE_AGAIN = 1,          /* display off: re-attach on the next compatible frame */
	SFDPP_LEAVE_OFF = 2,            /* explicit kern.hakios.sweetfb_dpp=0 */
	SFDPP_LEAVE_ERROR = 3,          /* copy, attach, or flip error */
};

struct sfdpp_retry {
	uint32_t quiet, quiet_need, streak;
	uint32_t frame_leaves, err_retries;
	uint32_t retries_total;
	uint8_t again_now, given_up, recovery_pending;
};

static inline void
sfdpp_retry_init(struct sfdpp_retry *r)
{
	*r = (struct sfdpp_retry){
		.quiet = SFDPP_QUIET_BASE,
		.quiet_need = SFDPP_QUIET_BASE,
	};
}

static inline void
sfdpp_retry_rearm(struct sfdpp_retry *r)
{
	r->quiet = SFDPP_QUIET_BASE;
	r->quiet_need = SFDPP_QUIET_BASE;
	r->streak = 0;
	r->frame_leaves = 0;
	r->err_retries = 0;
	r->again_now = 0;
	r->given_up = 0;
	r->recovery_pending = 0;
}

/* Advance one eligible single-layer frame; returns 1 when the present path should try DPP. */
static inline int
sfdpp_retry_tick_wanted(struct sfdpp_retry *r, int want, int attached)
{
	if (!want || r->given_up) {
		return 0;
	}
	if (attached || r->again_now) {
		return 1;
	}
	if (r->quiet < r->quiet_need) {
		r->quiet++;
		return 0;
	}
	return 1;
}

static inline void
sfdpp_retry_on_attached(struct sfdpp_retry *r)
{
	if (r->recovery_pending) {
		r->retries_total++;
		r->recovery_pending = 0;
	}
	r->again_now = 0;
	r->quiet = 0;
	r->streak = 0;
}

static inline void
sfdpp_retry_on_frame(struct sfdpp_retry *r)
{
	r->streak++;
	if (r->streak >= SFDPP_STABLE_FRAMES) {
		r->frame_leaves = 0;
		r->err_retries = 0;
		r->quiet_need = SFDPP_QUIET_BASE;
	}
}

static inline uint32_t
sfdpp_backoff_step(uint32_t cur, uint32_t count)
{
	if (count == 0) {
		return SFDPP_QUIET_BASE;
	}
	uint32_t next = cur < SFDPP_QUIET_BASE ? SFDPP_QUIET_BASE : (cur << 1);
	return next > SFDPP_QUIET_MAX ? SFDPP_QUIET_MAX : next;
}

/* Record a detach or failed attach; returns 1 if DPP has exceeded bounded retries and given up. */
static inline int
sfdpp_retry_on_leave(struct sfdpp_retry *r, int kind)
{
	r->streak = 0;
	if (kind == SFDPP_LEAVE_OFF) {
		r->again_now = 0;
		r->recovery_pending = 0;
		r->quiet = SFDPP_QUIET_BASE;
		r->quiet_need = SFDPP_QUIET_BASE;
		return r->given_up;
	}
	if (kind == SFDPP_LEAVE_AGAIN) {
		r->again_now = 1;
		return r->given_up;
	}
	r->again_now = 0;
	r->quiet = 0;
	if (kind == SFDPP_LEAVE_FRAME) {
		r->quiet_need = sfdpp_backoff_step(r->quiet_need, r->frame_leaves);
		r->frame_leaves++;
		r->recovery_pending = 1;
		return r->given_up;
	}
	if (kind == SFDPP_LEAVE_ERROR) {
		if (++r->err_retries > SFDPP_MAX_ERR_RETRIES) {
			r->given_up = 1;
			r->recovery_pending = 0;
			return 1;
		}
		r->quiet_need = sfdpp_backoff_step(r->quiet_need, r->err_retries - 1u);
		r->recovery_pending = 1;
		return 0;
	}
	return r->given_up;
}

#endif
