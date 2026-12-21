/* SPDX-License-Identifier: MIT-0 */
/*
 * What a SoC has a say in when its DWC3 is set up as a USB device (hakios.dwc3.c, core_init()): the bus bursts, the USB
 * 2.0 PHY interface's quirks, the reference clock's period. One const table per SoC (hakios.exynos_usb_tune.h,
 * hakios.lga_usb_port.h), each register's new value worked out here from what is in it. Plain C with no kernel headers:
 * tools/dwc3_tune_test.c runs it on a computer (tools/dwc3-tune-test.sh).
 *
 * GCTL's direction is not in the table: it is always "device". This kernel has no USB host mode.
 *
 * Sources: the fields are hakios.dwc3_regs.h's. The reference clock's arithmetic is a fact of the DWC3 as mainline
 * Linux's dwc3_ref_clk_period() and dwc3_frame_length_adjustment() document it (drivers/usb/dwc3/core.c, GPL-2.0, read
 * for the facts, no code taken): the period in whole nanoseconds, what that rounding loses in steps of 8 ppm, and how
 * often the clock goes into 480 MHz.
 */
#ifndef _HAKIOS_DWC3_TUNE_H_
#define _HAKIOS_DWC3_TUNE_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.dwc3_regs.h"

struct dwc3_tune {
	uint32_t        gusb2_clear;            /* GUSB2PHYCFG bits always cleared; SUSPHY is the caller's */
	uint32_t        gctl_set;               /* never the direction: dwc3_tune_gctl() leaves those bits out */
	uint32_t        gsbuscfg0_clear, gsbuscfg0_set;
	bool            reqinfo;                /* GSBUSCFG0's request info, on the cores that have it */
	uint32_t        gsbuscfg1_set;
	uint32_t        guctl_set;
	uint16_t        refclk_ns;              /* GUCTL's period as the vendor gives it; 0: from refclk_hz */
	uint32_t        refclk_hz;              /* 0: GFLADJ is left as it is */
	uint8_t         sof_30mhz;              /* GFLADJ's frame length at the 30 MHz side; 0: left as it is */
	bool            refclk_lpm_sel;         /* GFLADJ: the reference clock counts frames in low power */
	uint16_t        reset_settle_ms;        /* from the end of the soft reset to the PHY interface's first register */
};

static inline bool
dwc3_is_usb31(uint32_t gsnpsid)
{
	return (gsnpsid & 0xffff0000u) == 0x33310000u;
}

static inline bool
dwc3_is_known(uint32_t gsnpsid)
{
	return (gsnpsid & 0xffff0000u) == 0x55330000u || dwc3_is_usb31(gsnpsid);
}

static inline uint32_t
dwc3_tune_gusb2(const struct dwc3_tune *t, uint32_t v, bool susphy)
{
	v &= ~(t->gusb2_clear | GUSB2_SUSPHY);
	return susphy ? v | GUSB2_SUSPHY : v;
}

static inline uint32_t
dwc3_tune_gctl(const struct dwc3_tune *t, uint32_t v)
{
	v &= ~(GCTL_SCALEDOWN_MASK | GCTL_PRTCAPDIR_MASK);
	return v | (t->gctl_set & ~GCTL_PRTCAPDIR_MASK) | GCTL_PRTCAP_DEVICE;
}

static inline uint32_t
dwc3_tune_gsbuscfg0(const struct dwc3_tune *t, uint32_t v, uint32_t gsnpsid)
{
	v = (v & ~t->gsbuscfg0_clear) | t->gsbuscfg0_set;
	if (t->reqinfo && (dwc3_is_usb31(gsnpsid) || gsnpsid >= 0x5533220au)) {
		v |= GSBUSCFG0_REQINFO;
	}
	return v;
}

/* the reference clock's period in whole nanoseconds, as GUCTL has room for it (10 bits); 0: a rate it cannot say */
static inline uint32_t
dwc3_refclk_ns(uint32_t hz)
{
	uint32_t ns = hz != 0 ? 1000000000u / hz : 0;
	return ns <= 0x3ffu ? ns : 0;
}

static inline uint32_t
dwc3_tune_guctl(const struct dwc3_tune *t, uint32_t v)
{
	uint32_t ns = t->refclk_ns != 0 ? t->refclk_ns : dwc3_refclk_ns(t->refclk_hz);

	v |= t->guctl_set;
	return ns != 0 ? (v & ~GUCTL_REFCLKPER_MASK) | GUCTL_REFCLKPER(ns) : v;
}

static inline uint32_t
dwc3_tune_gfladj(const struct dwc3_tune *t, uint32_t v)
{
	uint32_t ns = dwc3_refclk_ns(t->refclk_hz);

	if (ns != 0) {
		/* 125000 x (10^9 / (rate x period) - 1): the period's rounding, in steps of 8 ppm */
		uint64_t lost = 125000ull * 1000000000ull / ((uint64_t)t->refclk_hz * ns) - 125000ull;
		uint32_t times = 480000000u / t->refclk_hz;     /* 240 MHz, in halves */

		v &= ~(GFLADJ_REFCLK_FLADJ_MASK | GFLADJ_240MHZDECR_MASK);
		v |= ((uint32_t)lost << 8) & GFLADJ_REFCLK_FLADJ_MASK;
		v |= ((times >> 1) & 0x7fu) << 24 | (times & 1u) << 31;
		if (t->refclk_lpm_sel) {
			v |= GFLADJ_REFCLK_LPM_SEL;
		}
	}
	if (t->sof_30mhz != 0) {
		v = (v & ~GFLADJ_30MHZ_MASK) | GFLADJ_30MHZ_SDBND_SEL | (t->sof_30mhz & GFLADJ_30MHZ_MASK);
	}
	return v;
}

#endif /* _HAKIOS_DWC3_TUNE_H_ */
