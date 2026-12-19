/* SPDX-License-Identifier: MIT-0 */
/*
 * Which cores the scheduler is offered while the interface is in use (iOS 27 on the Galaxy S9; docs/ios27/PACING.md), as
 * plain C tested on the host (tools/ui-cores-test.sh). Copied into the fork as bsd/dev/hakios.ui_cores.h
 * (profiles/ios-27.copy); the governor (bsd/dev/hakios.exynos_cpufreq.c) goes through it.
 *
 * Why: XNU here is symmetric (hw.nperflevels=1, one processor set). sweetspeed&65536 offers the scheduler cpu0 (an A55, the
 * boot processor) and the four M3s (0xf1). The UI's main threads then spend 16 to 25 % of their time on cpu0, which the
 * governor keeps at 455-715 MHz while the M3s run at 1794 MHz, and a frame whose work lands there is late.
 *
 * kern.hakios.ui_cpu0 (UICORES_*):
 *   0  cpu0 offered as before: the mask is the caller's, untouched
 *   1  cpu0 not offered while the interface is in use (a finger down, frames moving) and for UICORES_LINGER_MS after the
 *      last such look; offered again once still
 *   2  cpu0 never offered
 * A recommendation moves no bound thread (an FP16 pin to an A55, a per-CPU kernel thread) and no interrupt: cpu0 still
 * runs those. The mask given back always keeps a core other than cpu0, or is the caller's own.
 *
 * Nothing here talks to hardware, takes a lock or allocates; the caller owns the state.
 */
#ifndef HAKIOS_UI_CORES_H
#define HAKIOS_UI_CORES_H

#include <stdbool.h>
#include <stdint.h>

#define UICORES_OFFERED         0u      /* cpu0 offered as before */
#define UICORES_OFF_IN_USE      1u      /* cpu0 not offered while the interface is in use */
#define UICORES_OFF_ALWAYS      2u      /* cpu0 never offered */
#define UICORES_MODE_MAX        UICORES_OFF_ALWAYS
#define UICORES_CPU0            0x1u    /* cpu0's bit in a recommended-cores mask */
#define UICORES_LINGER_MS       500u    /* after the last look in use: cpu0 still not offered for this long */

struct uicores_state {
	uint64_t last_use_ms;   /* the last look that saw the interface in use */
	bool seen_use;          /* there has been one */
};

/* the mask to offer: `base` (what the rest of the governor offers), less cpu0 when this mode says so now */
static inline uint32_t
uicores_mask(uint32_t mode, uint32_t base, bool in_use, uint64_t now_ms, struct uicores_state *s)
{
	bool drop;

	if (in_use) {
		s->last_use_ms = now_ms;
		s->seen_use = true;
	}
	if ((base & ~UICORES_CPU0) == 0) {
		return base;            /* cpu0 is all there is: never leave the scheduler nothing */
	}
	switch (mode) {
	case UICORES_OFF_ALWAYS:
		drop = true;
		break;
	case UICORES_OFF_IN_USE:
		drop = s->seen_use && now_ms - s->last_use_ms < UICORES_LINGER_MS;
		break;
	default:
		drop = false;
		break;
	}
	return drop ? base & ~UICORES_CPU0 : base;
}

#endif /* HAKIOS_UI_CORES_H */
