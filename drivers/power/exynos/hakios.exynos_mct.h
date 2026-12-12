/* SPDX-License-Identifier: MIT-0 */
/*
 * The Exynos 9810's multi-core timer (MCT, mct@10040000 in the board's device tree: four global comparators and eight
 * per-core timers on SPIs 466 to 477), as far as stage 2 of docs/ios27/SLEEP.md needs it first: is it there, does its
 * free-running counter run, at what rate, and does a global comparator match when it should. Plain C tested on the host
 * (tools/exynos-mct-test.sh); copied into the fork as bsd/dev/hakios.exynos_mct.h, where bsd/dev/starlte_mct.c is the
 * only user (sysctl kern.hakios.mct_test; nothing at boot).
 *
 * Why it is wanted: the architected timer this port runs on stops with a core's power. Deep idle of every core at once
 * (SICD) needs a timer outside the cores to wake the first one; on this SoC that is the MCT's global comparator.
 *
 * The register layout below is the block's public description (the "samsung,exynos4210-mct" binding and Samsung's
 * manuals; offsets and bit positions are facts, no code is taken). The phone's first test only reads, and prints what
 * it reads, so a wrong offset shows before anything is written.
 */
#ifndef HAKIOS_EXYNOS_MCT_H
#define HAKIOS_EXYNOS_MCT_H

#include <stdbool.h>
#include <stdint.h>

#define MCT_PA                  0x10040000u
#define MCT_SIZE                0x1000u
#define MCT_CFG                 0x000u          /* bits 7:0 prescaler, 10:8 divider */
#define MCT_G_CNT_L             0x100u          /* the free-running counter, low and high words */
#define MCT_G_CNT_U             0x104u
#define MCT_G_COMP_L(i)         (0x200u + 0x10u * (i))
#define MCT_G_COMP_U(i)         (0x204u + 0x10u * (i))
#define MCT_G_TCON              0x240u
#define MCT_G_INT_CSTAT         0x244u          /* bit i: comparator i matched (write 1 to clear) */
#define MCT_G_INT_ENB           0x248u          /* bit i: comparator i raises its interrupt */
#define MCT_G_WSTAT             0x24Cu          /* a write to a global register has landed (write 1 to clear) */
#define MCT_G_TCON_START        (1u << 8)       /* the free-running counter runs */
#define MCT_G_TCON_COMP_EN(i)   (1u << (2u * (i)))
#define MCT_G_TCON_COMP_AUTO(i) (1u << (2u * (i) + 1u))
#define MCT_G_WSTAT_COMP_L(i)   (1u << (4u * (i)))
#define MCT_G_WSTAT_COMP_U(i)   (1u << (4u * (i) + 1u))
#define MCT_G_WSTAT_TCON        (1u << 16)
#define MCT_COMPARATORS         4u
#define MCT_TEST_COMP           3u              /* the comparator the test uses: the last, the one a clock-event user takes last */
#define MCT_SRC_HZ              26000000u       /* the block's clock on this board (the 26 MHz oscillator) */
#define MCT_RATE_PPM            2000u           /* the measured rate within this of the expected one */

/* a 64-bit counter from its two words: `hi_before` and `hi_after` are the high word read before and after the low one;
 * false when the low word carried in between (read again) */
static inline bool
mct_cnt_join(uint32_t hi_before, uint32_t lo, uint32_t hi_after, uint64_t *out)
{
	if (hi_before != hi_after) {
		return false;
	}
	*out = ((uint64_t)hi_before << 32) | lo;
	return true;
}

/* the counter's rate in Hz as MCT_CFG sets it: the source over (prescaler + 1), over 2^divider (dividers 0 to 4) */
static inline uint32_t
mct_cfg_hz(uint32_t src_hz, uint32_t cfg)
{
	uint32_t psc = (cfg & 0xffu) + 1u, div = (cfg >> 8) & 7u;

	if (div > 4u) {
		div = 4u;
	}
	return (src_hz / psc) >> div;
}

/* the rate measured: `cnt_delta` counts in `ns_delta` nanoseconds of the kernel's clock (0 if no time passed) */
static inline uint64_t
mct_rate_hz(uint64_t cnt_delta, uint64_t ns_delta)
{
	if (ns_delta == 0) {
		return 0;
	}
	if (cnt_delta > UINT64_MAX / 1000000000u) {
		return cnt_delta / (ns_delta / 1000000000u ? ns_delta / 1000000000u : 1u);
	}
	return cnt_delta * 1000000000u / ns_delta;
}

/* is the measured rate the expected one, within `ppm` parts in a million? */
static inline bool
mct_rate_ok(uint64_t rate_hz, uint32_t expect_hz, uint32_t ppm)
{
	uint64_t slack = (uint64_t)expect_hz * ppm / 1000000u;

	return expect_hz != 0 && rate_hz + slack >= expect_hz && rate_hz <= (uint64_t)expect_hz + slack;
}

/* the comparator value `ms` milliseconds after the count `now`, at `rate_hz` (it does not wrap: it stops at the top) */
static inline uint64_t
mct_comp_after(uint64_t now, uint32_t rate_hz, uint32_t ms)
{
	uint64_t add = (uint64_t)rate_hz * ms / 1000u;

	return now > UINT64_MAX - add ? UINT64_MAX : now + add;
}

/* G_TCON for the test: the counter running and comparator `comp` armed for one match (no auto-reload); every other
 * comparator's bits are left exactly as they were */
static inline uint32_t
mct_tcon_arm(uint32_t tcon, uint32_t comp)
{
	return (tcon | MCT_G_TCON_START | MCT_G_TCON_COMP_EN(comp)) & ~MCT_G_TCON_COMP_AUTO(comp);
}

/*
 * And after the test: comparator `comp`'s two bits as they were before it, every other bit as it is now. The counter's
 * START is never cleared here, whatever it was before: the counter may be what the cores' own timers are clocked from,
 * and a rule that cannot stop it is safe wherever stage 2 uses it.
 */
static inline uint32_t
mct_tcon_disarm(uint32_t tcon_now, uint32_t tcon_before, uint32_t comp)
{
	uint32_t mine = MCT_G_TCON_COMP_EN(comp) | MCT_G_TCON_COMP_AUTO(comp);

	return (tcon_now & ~mine) | (tcon_before & mine);
}

/*
 * What one comparator test showed. The test arms the comparator in G_TCON and watches its bit of G_INT_CSTAT without
 * ever setting its bit of G_INT_ENB (there is no handler). Nothing read so far says that the status bit latches while
 * the enable bit is clear, so "no flag" alone has two causes; what is read back while the comparator is armed, and
 * the counter after the wait, tell them apart:
 */
enum mct_match {
	MCT_MATCH_SEEN = 0,             /* the flag latched: the comparator matches, and its status needs no enable */
	MCT_MATCH_NOT_ARMED,            /* the comparator's value, its enable or the counter's START did not read back as
	                                 * written: the writes did not land where this file thinks the registers are */
	MCT_MATCH_PASSED_NO_FLAG,       /* armed as written, the counter went past the value, no flag: the status bit most
	                                 * likely latches only with its interrupt enabled (G_INT_ENB) */
	MCT_MATCH_NOT_REACHED,          /* armed as written, the counter has not reached the value: it slowed or stopped,
	                                 * or the wait was too short; nothing is known of the comparator */
};

/* `flag`: the bit was seen in G_INT_CSTAT; comp_written/comp_read: the 64-bit value written and read back; tcon_read:
 * G_TCON read back while armed; count_after: the counter after the wait (or when the flag was seen) */
static inline enum mct_match
mct_match_verdict(bool flag, uint64_t comp_written, uint64_t comp_read, uint32_t tcon_read, uint32_t comp, uint64_t count_after)
{
	if (flag) {
		return MCT_MATCH_SEEN;
	}
	if (comp_read != comp_written || (tcon_read & MCT_G_TCON_COMP_EN(comp)) == 0 || (tcon_read & MCT_G_TCON_START) == 0) {
		return MCT_MATCH_NOT_ARMED;
	}
	return count_after >= comp_written ? MCT_MATCH_PASSED_NO_FLAG : MCT_MATCH_NOT_REACHED;
}

static inline const char *
mct_match_name(enum mct_match m)
{
	switch (m) {
	case MCT_MATCH_SEEN:            return "matched";
	case MCT_MATCH_NOT_ARMED:       return "NO match: the comparator did not read back as armed (the writes did not land there)";
	case MCT_MATCH_PASSED_NO_FLAG:  return "NO flag though the counter passed the armed value: the status most likely needs G_INT_ENB";
	case MCT_MATCH_NOT_REACHED:     return "NO match and the counter has not reached the value: the counter, not the comparator";
	}
	return "?";
}

/* may the test use comparator `comp`? Only one that nothing else has armed or given an interrupt */
static inline bool
mct_comp_free(uint32_t tcon, uint32_t int_enb, uint32_t comp)
{
	return comp < MCT_COMPARATORS && (tcon & MCT_G_TCON_COMP_EN(comp)) == 0 && (int_enb & (1u << comp)) == 0;
}

#endif /* HAKIOS_EXYNOS_MCT_H */
