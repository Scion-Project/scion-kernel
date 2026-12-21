/* SPDX-License-Identifier: MIT-0 */
/*
 * The Exynos 9810's say in how its DWC3 is set up (hakios.dwc3_tune.h). From the BSP's core.c and the phone's device
 * tree: dwc3_core_config() (:140-186) for the bus, snps,dis-u2-freeclk-exists-quirk (:761, 921) for GUSB2PHYCFG and
 * GCTL's SOFITPSYNC, the period 0x14 as the BSP writes it. GFLADJ is left alone, as it leaves it.
 */
#ifndef _HAKIOS_EXYNOS_USB_TUNE_H_
#define _HAKIOS_EXYNOS_USB_TUNE_H_

#include "hakios.dwc3_tune.h"

static const struct dwc3_tune exynos9810_dwc3_tune = {
	.gusb2_clear = GUSB2_U2_FREECLK_EXISTS | GUSB2_ENBLSLPM,
	.gctl_set = GCTL_SOFITPSYNC,
	.gsbuscfg0_set = GSBUSCFG0_INCRBRSTEN | GSBUSCFG0_INCR16BRSTEN,
	.reqinfo = true,
	.gsbuscfg1_set = GSBUSCFG1_BREQLIMIT(3),
	.guctl_set = GUCTL_USBHSTINAUTORETRYEN,
	.refclk_ns = 0x14,
};

#endif /* _HAKIOS_EXYNOS_USB_TUNE_H_ */
