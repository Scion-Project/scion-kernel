/* SPDX-License-Identifier: MIT-0 */
/*
 * Quieter diagnostics while the Galaxy S9's screen is off (iOS 27; docs/ios27/SLEEP.md, stage 1), as plain C tested on the
 * host (tools/quiet-diag-test.sh). Copied into the fork as bsd/dev/hakios.quiet_diag.h (profiles/ios-27.copy); the
 * persistent log's thread (bsd/dev/herolte_log.c) and the governor (bsd/dev/hakios.exynos_cpufreq.c) go through it.
 *
 * Two things keep a dark phone busy only to describe itself: the console ring written to UFS every 10 s (the UFS link
 * and its regulators woken each time), and the governor's summary lines every second (about three lines a second into
 * that ring, which is most of what the 10 s write then has to carry). Each rule is off unless its boot-argument names a
 * value (0, or none: exactly today's behaviour) and gives today's behaviour back when the screen is on.
 *
 *   herolog_off_s=S   with the screen off for 10 s: the ring is written every S seconds (20 to 600) instead of every 10,
 *                     and still at once when a quarter of the ring is waiting (no line is lost to a wrap). The thread's
 *                     10 s tick, its heartbeat line and sweetreboot's count are untouched; a panic's and a reboot's own
 *                     flush are untouched. The cost: a hang with the screen off loses up to S seconds of lines, not 10.
 *   gov_off_log=S     with the screen off for 10 s: the governor's summary every S seconds (at most 3600) instead of
 *                     every cpufreq_gov_log= seconds; never more often than that, and none stays none.
 *
 * Nothing here talks to hardware, takes a lock or allocates.
 */
#ifndef HAKIOS_QUIET_DIAG_H
#define HAKIOS_QUIET_DIAG_H

#include <stdbool.h>
#include <stdint.h>

#define QDIAG_SETTLE_MS         10000u          /* the screen off this long before either rule holds */
#define QDIAG_LOG_OFF_S_MOST    600u            /* herolog_off_s= at most */
#define QDIAG_LOG_RING_PART     4u              /* a write at once when 1/4 of the ring is waiting */
#define QDIAG_GOV_OFF_S_MOST    3600u           /* gov_off_log= at most */

/*
 * The persistent log's thread, at each of its 10 s ticks: write the ring now? `since_write_s` is how long ago the last
 * write was, `waiting` how many bytes the ring gained since, `ring_size` its size (0: not known, always write).
 */
static inline bool
qdiag_log_write_now(uint32_t off_s, bool screen_off, uint64_t off_for_ms, uint32_t since_write_s, uint64_t waiting,
    uint32_t ring_size)
{
	if (off_s == 0 || !screen_off || off_for_ms < QDIAG_SETTLE_MS) {
		return true;
	}
	if (off_s > QDIAG_LOG_OFF_S_MOST) {
		off_s = QDIAG_LOG_OFF_S_MOST;
	}
	if (since_write_s >= off_s) {
		return true;
	}
	return waiting >= ring_size / QDIAG_LOG_RING_PART;
}

/* the governor's summary period in seconds: `base_s` (cpufreq_gov_log=; 0: none) unless gov_off_log= (`off_s`, 0: not
 * given) is set and the screen has been off for 10 s */
static inline uint32_t
qdiag_gov_log_s(uint32_t base_s, uint32_t off_s, bool screen_off, uint64_t off_for_ms)
{
	if (base_s == 0 || off_s == 0 || !screen_off || off_for_ms < QDIAG_SETTLE_MS) {
		return base_s;
	}
	if (off_s > QDIAG_GOV_OFF_S_MOST) {
		off_s = QDIAG_GOV_OFF_S_MOST;
	}
	return off_s > base_s ? off_s : base_s;
}

#endif /* HAKIOS_QUIET_DIAG_H */
