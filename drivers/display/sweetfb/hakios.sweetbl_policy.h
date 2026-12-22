/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.sweetbl_policy.h: what the S9's AppleARMBacklight (xnu iokit/Kernel/arm/SweetBacklight.cpp) tells CoreBrightness,
 * when the framebuffer honours iOS's own "display off", and when the backlight service takes itself away again. Plain C,
 * no kernel headers: tools/sweetbl_policy_test.c runs the same code on a host.
 *
 * Why (phone 2, 14 December, notes/scion/lockhang-1214.md). iOS 27 locks the phone in two steps: CoreBrightness first
 * moves its display container to display mode Off, and only then does CoreAnimation turn the display off (IOMFB selector
 * 12). With no backlight service CoreBrightness has no container, the first step never ends, BacklightServices' watchdogs
 * fire, and the next Power press is eaten: after a lock the first wake press was lost in 6 of 6 cycles (W 5 to 25 s).
 * With the bare service of xnu #130 (backlight-control and a brightness range), CoreBrightness found it and crashed
 * backboardd while it built the container: -[CBDisplayModuleiOS initWithBacklight:display:andContext:] ->
 * _DisplayCreateWithCapabilitiesAndID, a NULL read of the display's nits table. What it reads, as seen from its
 * behaviour on the phone and from the iOS 27.2.1 (24B156) frameworks of a restore image (read, not copied; nothing of
 * Apple's is in this file):
 *   - the backlight's calibration: without a capabilities dictionary, the service's "backlight-calibration-parameters", a
 *     dictionary of lMaxProduct, lMidProduct, lMinProduct, lMaxPanel, lMidPanel, lMinPanel (and, optionally,
 *     milliAmps2NitsScaleFactor), each a number in 16.16 fixed point (nits);
 *   - the nits table: "backlight-marketing-table", data of little-endian 32-bit 16.16 values, the nits of each step of
 *     the user's brightness, low to high. Without it the display's table stays NULL and is read (the crash).
 * The numbers below are ours: an S9 panel (AMOLED, about 2 to 500 nits for the user) on a power-2.2 curve, and the Pixel 10's
 * to 1000 nits on the same.
 *
 * What comes back (QEMU, 22 December 2026, iOS 27.3): CoreBrightness sets "brightness-nits" on the service, 16.16 nits, at
 * every step of the slider, of a dim and of a lock (0 at its end).
 */
#ifndef HAKIOS_SWEETBL_POLICY_H
#define HAKIOS_SWEETBL_POLICY_H

#include <stdint.h>

#define SBL_FIX(nits)           ((uint32_t)(nits) << 16)        /* whole nits in 16.16 */
#define SBL_NITS_MIN            2
#if defined(ARM64_BOARD_CONFIG_FRANKEL)         /* the Pixel 10: its panels reach 1400 nits in their normal range (hakios.gs_panels.h) */
#define SBL_NITS_MID            300
#define SBL_NITS_MAX            1000
#else
#define SBL_NITS_MID            150
#define SBL_NITS_MAX            500
#endif
#define SBL_TABLE_N             17              /* points of the nits table (0 % .. 100 % in 16ths) */

/* the calibration dictionary's keys and their 16.16 values (product: what the user is offered; panel: what it does) */
struct sbl_cal_entry { const char *key; uint32_t fixed; };
static const struct sbl_cal_entry sbl_calibration[] = {
	{ "lMaxProduct", SBL_FIX(SBL_NITS_MAX) }, { "lMidProduct", SBL_FIX(SBL_NITS_MID) },
	{ "lMinProduct", SBL_FIX(SBL_NITS_MIN) }, { "lMaxPanel", SBL_FIX(SBL_NITS_MAX) },
	{ "lMidPanel", SBL_FIX(SBL_NITS_MID) }, { "lMinPanel", SBL_FIX(SBL_NITS_MIN) },
};
#define SBL_CAL_N               (sizeof(sbl_calibration) / sizeof(sbl_calibration[0]))

/*
 * The nits table: SBL_TABLE_N 16.16 values, strictly rising, SBL_NITS_MIN + (SBL_NITS_MAX - SBL_NITS_MIN) * x^2.2 at
 * x = i / 16, rounded (the kernel has no floating point; tools/sweetbl_policy_test.c checks them against libm's pow).
 */
static const uint32_t sbl_marketing_table[SBL_TABLE_N] = {
#if defined(ARM64_BOARD_CONFIG_FRANKEL)
	0x00020000, 0x00043d33, 0x000c49bd, 0x001b1a7b, 0x0031457b, 0x004f3b8b, 0x0075585c, 0x00a3e9c8, 0x00db33ce,
	0x011b7302, 0x0164de27, 0x01b7a751, 0x0213fcb4, 0x027a0945, 0x02e9f52d, 0x0363e633, 0x03e80000,
#else
	0x00020000, 0x00031e07, 0x0007223b, 0x000e86cd, 0x0019969d, 0x002889f6, 0x003b8e97, 0x0052cb5b, 0x006e6230,
	0x008e714f, 0x00b3140c, 0x00dc6365, 0x010a7667, 0x013d6282, 0x01753bc1, 0x01b214fc, 0x01f40000,
#endif
};

/* "brightness-nits" as whole nits to give the panel: 0 (nothing to do) for the end of a lock, which the display's own off
 * makes dark, and never above what the table offers */
static inline uint32_t
sbl_nits_of(uint64_t fixed)
{
	uint64_t nits = (fixed + 0x8000) >> 16;

	if (fixed == 0) {
		return 0;
	}
	return nits < SBL_NITS_MIN ? SBL_NITS_MIN : nits > SBL_NITS_MAX ? SBL_NITS_MAX : (uint32_t)nits;
}

/*
 * iOS's own "display off" (IOMFB selector 12 with 0). backboardd also asks for it on its own when it starts (the boot or
 * a respring: on, 10 to 15 s later off, 6 s later on again), and that one must not blank a phone the user is looking at
 * (a5fb_keep_on). Honoured: within SBL_OFF_PRESS_NS of a Power press (the user locked it), or once this client has had
 * the display for SBL_OFF_SETTLE_NS (auto-lock, a lock by any other path). Times in ns, 0 = never.
 */
#define SBL_OFF_PRESS_NS        3000000000ULL
#define SBL_OFF_SETTLE_NS       30000000000ULL
static inline int
sbl_off_allowed(uint64_t now, uint64_t press, uint64_t first_power)
{
	if (press != 0 && now >= press && now - press <= SBL_OFF_PRESS_NS) {
		return 1;
	}
	return first_power != 0 && now >= first_power && now - first_power >= SBL_OFF_SETTLE_NS;
}

/*
 * The way back, in this boot (no file, no reboot): backboardd's framebuffer client going away SBL_REVERT_DEATHS times in
 * a row less than SBL_REVERT_LIFE_NS after it opened, while the backlight service is published, is a crash loop of
 * CoreBrightness: the service is withdrawn, and the next backboardd finds no backlight, as before this change. A life
 * longer than that (a respring after a day) starts the count again. A reboot starts it again too (this is memory).
 * backboardd holds three framebuffer clients: each process counts once, at the first of its clients to go (by pid; phone
 * 2, 15 December: one kill counted three times withdrew the service after a single crash).
 */
#define SBL_REVERT_DEATHS       2
#define SBL_REVERT_LIFE_NS      120000000000ULL
struct sbl_revert { uint32_t short_deaths; int withdrawn; int last_pid; };
static inline int
sbl_client_gone(struct sbl_revert *r, int pid, uint64_t lived_ns, int published)
{
	if (r->withdrawn || !published || pid == r->last_pid) {
		return 0;
	}
	r->last_pid = pid;
	if (lived_ns >= SBL_REVERT_LIFE_NS) {
		r->short_deaths = 0;
		return 0;
	}
	if (++r->short_deaths >= SBL_REVERT_DEATHS) {
		r->withdrawn = 1;
		return 1;
	}
	return 0;
}

/*
 * System sleep. Once iOS's display off is honoured, powerd puts the system to idle sleep about 9 s later (phone 2, 14
 * December: "Sleep Reason Idle Sleep", ON_STATE->SLEEP_STATE, IOCPUSleepKernel), and this kernel cannot suspend a CPU:
 * SweetCPU.cpp panics ("CPU halt/suspend is not implemented") and the phone resets into TWRP. So IOPMrootDomain is told
 * that sleep is disabled (its gSleepDisabledFlag, as a device tree's "sleep-disabled" would), unless the boot argument
 * sweetsleep is non-zero (for whoever builds suspend and its wake sources, docs/ios27/SLEEP.md stage 2). The screen
 * still goes off; the system stays on, as it did before any display off was honoured.
 */
static inline int
sbl_sleep_disabled(uint32_t sweetsleep)
{
	return sweetsleep == 0;
}

#endif /* HAKIOS_SWEETBL_POLICY_H */
