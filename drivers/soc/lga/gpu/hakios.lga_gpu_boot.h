/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's GPU firmware from handed over to running and answering, in plain C with no kernel headers
 * (tools/lga_gpu_boot_test.c runs it on a computer against a model of the firmware, tools/lga-gpu-boot-test.sh).
 * The hand-over itself is hakios.lga_gpu_fw.h's; hakios.lga_gpu_boot.c fills in struct lga_gpu_boot_hw and calls:
 *
 *   lga_gpu_boot_start()    the memory the firmware and this side share laid out, the core powered, the secure
 *                           monitor asked to start the firmware (one call, once), and the firmware's own word that it
 *                           started waited for
 *   lga_gpu_boot_health()   two commands: the stock driver's "are you there", which has to be taken off the ring, and
 *                           one that changes nothing and has to come back executed. The second is not sent behind a
 *                           first that was not taken
 *   lga_gpu_boot_stop()     the firmware stopped and the core off, for a restart: lga_gpu_boot_start() after it lays
 *                           the shared memory out again. The firmware's image stays where the hand-over put it, and
 *                           is not handed over a second time
 *
 * What goes wrong and what is then done: the shared memory refused, no power: nothing is started. The start refused:
 * the core is powered off again. A firmware that was started and does not say so, or does not answer: everything is
 * left as it is and said, because a running firmware's core is not to be switched off under it. Stopping it is for
 * whoever decides that it is beyond help (hakios.pvr_recovery.h); a stop the monitor refuses leaves the core on.
 *
 * A firmware that started and already has a message for this side is not a clean start, and `trouble` says so: on the
 * Pixel 10 Pro it was a report of a fault of its own while it was starting (see hakios.pvr_fwshare.h's coremem_off),
 * after which it recovered and answered as if nothing had been. An answer alone is therefore not called clean.
 *
 * Sources: the order, the monitor's call and the waits are those the Pixel 10 Pro port ran on that phone (Anders
 * Madsen, blazer_gpu_tipc.c, MIT; see NOTICE). Rewritten. Not yet run by this kernel on a phone.
 */
#ifndef _HAKIOS_LGA_GPU_BOOT_H_
#define _HAKIOS_LGA_GPU_BOOT_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.lga_gpu_fw.h"
#include "hakios.pvr_fwif_71_job.h"
#include "hakios.pvr_kccb.h"

/* the one call to the secure monitor that this makes, and its two arguments */
#define LGA_GPU_SMC             0xc300000cu
#define LGA_GPU_SMC_START       1u
#define LGA_GPU_SMC_STOP        2u
/* the core as the device tree describes it */
#define LGA_GPU_CORE_HZ         300000000u
#define LGA_GPU_TIMER_HZ        38400000u
#define LGA_GPU_SHADER_UNITS    0x3u            /* a mask: two of them, and ray tracing in both */
#define LGA_GPU_RAY_UNITS       0x3u
#define LGA_GPU_IDLE_MS         60000u          /* idle this long before it asks to be switched off, which nobody here does yet */

#define LGA_GPU_STARTED_MS      1000u
#define LGA_GPU_ACTIVE_MS       3000u
#define LGA_GPU_TAKEN_MS        1000u
#define LGA_GPU_EXECUTED_MS     1000u
#define LGA_GPU_IDLE_OFF_MS     500u            /* from asked to switch itself off to having done it */
#define LGA_GPU_NEVER           0xffffffffu

struct lga_gpu_boot_hw {
	struct pvr_share_io share;                      /* the shared part of the reserved range; its ctx is every call's */
	const char *(*power)(void *ctx, bool on);       /* the core, up to known (lga_gpu_power_on()) or off: NULL when done */
	uint32_t (*start)(void *ctx);                   /* the monitor's call: 0 for done */
	void (*ring)(void *ctx);                        /* the firmware told to look at its ring */
	void (*flush)(void *ctx);                       /* everything written so far is out */
	void (*wait_ms)(void *ctx, uint32_t ms);
	uint32_t (*stop)(void *ctx);                    /* the monitor's other call: 0 for done */
};

struct lga_gpu_boot_state {
	struct pvr_share share;
	bool running;                                   /* the firmware said it started */
	uint32_t refused;                               /* the monitor's answer, when it was not 0 */
	uint32_t started_ms, active_ms;                 /* how long each took; LGA_GPU_NEVER: it did not */
	uint32_t taken_ms, executed_ms;
	uint32_t trouble;                               /* the type of the first message it had for this side: 0 is none */
};

/* waits up to `ms` for `done`; how long it took, or LGA_GPU_NEVER */
static inline uint32_t
lga_gpu_boot_wait(const struct lga_gpu_boot_hw *hw, const struct lga_gpu_boot_state *s, uint32_t ms, uint32_t slot,
    int (*done)(const struct pvr_share_io *io, const struct pvr_share *share, uint32_t slot))
{
	for (uint32_t waited = 0; ; waited++) {
		if (done(&hw->share, &s->share, slot)) {
			return waited;
		}
		if (waited == ms) {
			return LGA_GPU_NEVER;
		}
		hw->wait_ms(hw->share.ctx, 1);
	}
}

static inline int
lga_gpu_boot_is_started(const struct pvr_share_io *io, const struct pvr_share *share, uint32_t slot)
{
	(void)slot;
	return pvr_share_started(io, share);
}

static inline int
lga_gpu_boot_is_active(const struct pvr_share_io *io, const struct pvr_share *share, uint32_t slot)
{
	(void)slot;
	return pvr_share_active(io, share);
}

/* NULL with the firmware running; else why not */
static inline const char *
lga_gpu_boot_start(const struct lga_gpu_boot_hw *hw, struct lga_gpu_boot_state *s)
{
	static const struct pvr_share_cfg cfg = {
		.reserved_pa = LGA_GPU_FW_PA, .core_hz = LGA_GPU_CORE_HZ, .soc_hz = LGA_GPU_TIMER_HZ,
		.apm_ms = LGA_GPU_IDLE_MS, .pow_units = LGA_GPU_SHADER_UNITS, .rac_units = LGA_GPU_RAY_UNITS,
		.coremem_off = LGA_GPU_FW_OFF_CDATA,
	};
	const char *why;

	*s = (struct lga_gpu_boot_state){ .started_ms = LGA_GPU_NEVER, .active_ms = LGA_GPU_NEVER,
		.taken_ms = LGA_GPU_NEVER, .executed_ms = LGA_GPU_NEVER };
	if (pvr_share_build(&hw->share, &cfg, &s->share) != PVR_SHARE_OK) {
		return "the memory shared with the firmware could not be laid out: nothing started";
	}
	hw->flush(hw->share.ctx);
	if ((why = hw->power(hw->share.ctx, true)) != NULL) {
		return why;
	}
	s->refused = hw->start(hw->share.ctx);
	if (s->refused != 0) {
		(void)hw->power(hw->share.ctx, false);  /* what fails here is not said: the refusal was first */
		return "the secure monitor refused to start the firmware: the core is off again";
	}
	s->started_ms = lga_gpu_boot_wait(hw, s, LGA_GPU_STARTED_MS, 0, lga_gpu_boot_is_started);
	if (s->started_ms == LGA_GPU_NEVER) {
		return "the firmware was started and does not say so: left as it is";
	}
	s->running = true;
	s->active_ms = lga_gpu_boot_wait(hw, s, LGA_GPU_ACTIVE_MS, 0, lga_gpu_boot_is_active);  /* the stock driver never looks */
	s->trouble = pvr_fwccb_first(&hw->share, &s->share);
	return NULL;
}

/* one command, taken off the ring; its slot, or a negative */
static inline int
lga_gpu_boot_command(const struct lga_gpu_boot_hw *hw, struct lga_gpu_boot_state *s, uint32_t type)
{
	const int slot = pvr_kccb_post(&hw->share, &s->share, type, NULL, 0, 1, hw->flush);

	if (slot < 0) {
		return -1;
	}
	hw->ring(hw->share.ctx);
	s->taken_ms = lga_gpu_boot_wait(hw, s, LGA_GPU_TAKEN_MS, (uint32_t)slot, pvr_kccb_consumed);
	return s->taken_ms == LGA_GPU_NEVER ? -1 : slot;
}

/* NULL when both were answered; else which was not. Only for a firmware that is running */
static inline const char *
lga_gpu_boot_health(const struct lga_gpu_boot_hw *hw, struct lga_gpu_boot_state *s)
{
	int slot;

	if (!s->running) {
		return "the firmware is not running: nothing asked";
	}
	if (lga_gpu_boot_command(hw, s, PVR71_CMD_HEALTH) < 0) {
		return "the firmware did not take \"are you there\" off its ring";
	}
	slot = lga_gpu_boot_command(hw, s, PVR71_CMD_STATEFLAGS);
	if (slot < 0) {
		return "the firmware did not take the second command off its ring";
	}
	s->executed_ms = lga_gpu_boot_wait(hw, s, LGA_GPU_EXECUTED_MS, (uint32_t)slot, pvr_kccb_result);
	if (s->trouble == 0) {
		s->trouble = pvr_fwccb_first(&hw->share, &s->share);
	}
	if (s->executed_ms == LGA_GPU_NEVER) {
		return "the firmware took the second command and did not execute it";
	}
	return pvr_kccb_result(&hw->share, &s->share, (uint32_t)slot) == 1 ? NULL :
	       "the firmware executed the second command and reported an error";
}

/* `answers`: the firmware still does, and is asked to finish and switch itself off first; one that does not is not
 * waited for. NULL with the core off; else why it is still on */
static inline const char *
lga_gpu_boot_stop(const struct lga_gpu_boot_hw *hw, struct lga_gpu_boot_state *s, bool answers)
{
	static const uint32_t off[2] = { PVR71_POWER_OFF, 1 };
	const char *why;

	if (!s->running) {
		return "the firmware is not running: nothing to stop";
	}
	if (answers && pvr_kccb_post(&hw->share, &s->share, PVR71_CMD_POWER, off, 2, 0, hw->flush) >= 0) {
		hw->ring(hw->share.ctx);
		for (uint32_t ms = 0; ms < LGA_GPU_IDLE_OFF_MS &&
		    hw->share.rd32(hw->share.ctx, s->share.sysdata + PVR71_SD_POWER) != 0; ms++) {
			hw->wait_ms(hw->share.ctx, 1);
		}
	}
	if ((s->refused = hw->stop(hw->share.ctx)) != 0) {
		return "the secure monitor refused to stop the firmware: the core is left on";
	}
	s->running = false;
	why = hw->power(hw->share.ctx, false);
	return why;
}

#endif /* _HAKIOS_LGA_GPU_BOOT_H_ */
