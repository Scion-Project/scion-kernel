/* SPDX-License-Identifier: MIT-0 */
/*
 * The Tensor G5's USB port ("google,lga-dwc3" and "google,lga-usb-phy"): where it is, its glue's registers, and its
 * clocks, resets and power domains by the CPM's numbers. Facts only, plain C; the sequence over them is
 * hakios.lga_usb_seq.h.
 *
 * Sources. The addresses, the CPM's numbers and the DWC3's properties: the Pixel 10's stock device tree (Google's
 * factory image CP3A.261005.005: usb3@c450000, dwc3@c400000, usb_phy@c410000, hsion_*_clk, hsion_resets,
 * hsio_n_usb_pd, hsio_n_usb_psw_pd, abl@be000000, usb_ref_clk), which mainline's bindings agree with
 * (Documentation/devicetree/bindings/usb/google,lga-dwc3.yaml and phy/google,lga-usb-phy.yaml). The registers' fields:
 * mainline Linux's drivers for this SoC, by Google (drivers/usb/dwc3/dwc3-google.c, drivers/phy/phy-google-usb.c;
 * GPL-2.0, read for the facts, no code taken).
 */
#ifndef _HAKIOS_LGA_USB_PORT_H_
#define _HAKIOS_LGA_USB_PORT_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.cpm_msg.h"
#include "hakios.dwc3_tune.h"

#define LGA_USB_DWC3_PA         0x0c400000ULL
#define LGA_USB_DWC3_SIZE       0xd060u
#define LGA_USB_CFG_PA          0x0c450000ULL   /* the glue's registers (usbcs_host_cfg_csr and what follows it) */
#define LGA_USB_CFG_SIZE        0x30u
#define LGA_USB_DP_PA           0x0c637000ULL   /* "usbdp_top": what the USB and DisplayPort PHYs share */
#define LGA_USB_DP_SIZE         0xa0u

/* the glue's registers, from LGA_USB_CFG_PA. Those of host mode (+0x0, +0x4) and of the wake-up interrupts (+0x20,
 * +0x24) are not named here: nothing in this kernel writes them */
#define LGA_USB_CFG19           0x14u           /* the USB 2.0 PHY's settings */
#define  LGA_USB_CFG19_FB_DIV_MASK (0xfffu << 8)
#define  LGA_USB_CFG19_FB_DIV(n) ((uint32_t)(n) << 8)
#define LGA_USB_CFG21           0x1cu
#define  LGA_USB_CFG21_ENABLE   (1u << 12)
#define  LGA_USB_CFG21_REF_SEL_MASK (7u << 13)
#define  LGA_USB_CFG21_TX_DIG_BYPASS (1u << 19)
#define LGA_USB_TOP_CTRL        0x2cu
#define  LGA_USB_TOP_CTRL_USB2ONLY (1u << 5)    /* the controller runs without the SuperSpeed PHY's clock */
/* usbdp_top, from LGA_USB_DP_PA */
#define LGA_USB_DP_PHY_CFG1     0x28u
#define  LGA_USB_DP_VBUSVALID   (1u << 17)      /* what the controller is told of VBUS; it switches no power */

#define LGA_USB_PLL_FB_DIV      368             /* the USB 2.0 PHY's PLL on its 19.2 MHz reference */

/* the SMMU in front of the controller's memory accesses (amb_smmu, "arm,smmu-v3", stream 0x8100): read, never written */
#define LGA_USB_SMMU_PA         0x05b80000ULL
#define LGA_USB_SMMU_SIZE       0x1000u
#define LGA_USB_SMMU_CR0        0x20u           /* bit 0: it translates (Arm IHI 0070, SMMU_CR0, SMMU_CR0ACK) */
#define LGA_USB_SMMU_CR0ACK     0x24u
#define LGA_USB_SMMU_GBPA       0x44u           /* bit 20: what bypasses it is refused (SMMU_GBPA.ABORT) */
#define  LGA_USB_SMMU_ABORT     (1u << 20)

/*
 * The memory the controller is given: the last MiB of the 16 MB the boot loader keeps for itself (abl@be000000,
 * "no-map", so no kernel owns it). Its own USB driver works in there, and the ios-on-pixel-10 port had the controller
 * move data in this very MiB on a Pixel 10 Pro (Anders Madsen; research/ios26-phaseb-r1, NOTICE). Whether the SMMU lets
 * the controller at any other memory is not known.
 */
#define LGA_USB_DMA_PA          0xbef00000ULL
#define LGA_USB_DMA_SIZE        0x100000u
#define LGA_USB_ABL_PA          0xbe000000ULL
#define LGA_USB_ABL_SIZE        0x1000000ULL

/* the CPM's numbers: a subsystem (CPM_SS_*), its power domains (CPM_PD_* and the tree's subdomain-id), and the clocks
 * and resets of one block (lpcm-id) */
struct lga_usb_port {
	uint8_t subsystem, pd_group, pd_top, pd_core;
	uint8_t lpcm;
	uint8_t rst_top_csr;                    /* the glue's registers' own */
	uint8_t clk_non_sticky, clk_sticky, clk_phy_apb;
	uint8_t rst_non_sticky, rst_sticky, rst_bus, rst_phy_apb;
	uint8_t clk_phy, rst_phy;
};

static const struct lga_usb_port lga_usb_port = {
	.subsystem = CPM_SS_HSIO_N, .pd_group = CPM_PD_HSIO_N, .pd_top = 0, .pd_core = 5,
	.lpcm = 5,
	.rst_top_csr = 0x06,
	.clk_non_sticky = 0x07, .clk_sticky = 0x08, .clk_phy_apb = 0x0e,
	.rst_non_sticky = 0x0a, .rst_sticky = 0x0b, .rst_bus = 0x0c, .rst_phy_apb = 0x09,
	.clk_phy = 0x11, .rst_phy = 0x0d,
};

/*
 * The DWC3's own settings: single INCR4 bursts (snps,incr-burst-type-adjustment = 4), a reference clock of 19.2 MHz
 * that also counts frames in low power (snps,gfladj-refclk-lpm-sel-quirk), a frame length of 0x20. The core is a
 * DWC_usb31, which wants 50 ms after its soft reset before the PHY's registers (up to version 1.80a; harmless later).
 */
static const struct dwc3_tune lga_dwc3_tune = {
	.gusb2_clear = GUSB2_ENBLSLPM,
	.gsbuscfg0_clear = GSBUSCFG0_BURST_MASK,
	.gsbuscfg0_set = GSBUSCFG0_INCR4BRSTEN,
	.refclk_hz = 19200000,
	.sof_30mhz = 0x20,
	.refclk_lpm_sel = true,
	.reset_settle_ms = 50,
};

#endif /* _HAKIOS_LGA_USB_PORT_H_ */
