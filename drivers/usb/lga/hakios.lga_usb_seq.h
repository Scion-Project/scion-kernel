/* SPDX-License-Identifier: MIT-0 */
/*
 * The Tensor G5's USB port from switched off to a running USB 2.0 PHY in device mode, and back, in plain C with no kernel
 * headers, so that tools/lga_usb_test.c runs it against a model of the port on a computer (tools/lga-usb-test.sh). The
 * glue (hakios.lga_usb.c) fills in struct lga_usb_hw with how the registers and the CPM are reached; each step returns
 * NULL when it is done, else why not as a sentence, having undone what it had done itself:
 *
 *   lga_usb_power_on()  the subsystem and the port's two power domains on, the glue's registers out of reset, the
 *                       controller told to run without SuperSpeed, its clocks on, its resets released. After it the
 *                       DWC3's registers can be read. Doing it again on a port that is up changes nothing
 *   lga_usb_phy_on()    the USB 2.0 PHY stopped if it ran, its clock on, its PLL set, its reset released, VBUS reported as
 *                       there, enabled. The PHY's tuning fields stay as the boot loader (or the reset) left them
 *   lga_usb_phy_stop()  the PHY disabled: one register, nothing asked of the CPM, for the way back to the loader
 *
 * High speed only. SuperSpeed's PHY needs Google's firmware in its RAM, which is theirs and not in this repository; its
 * clock, its reset and its registers are not touched here. Neither are the port's supplies, the repeater between
 * the PHY and the connector, the USB-C port controller and the charger: a computer gives the power, never this phone.
 *
 * Sources: hakios.lga_usb_port.h. The order is that of mainline's two drivers on a port without its SuperSpeed PHY, as a
 * port of mainline Linux had to change it for this chip (Omamobile's kernel, GPL-2.0, read for the fact: the PHY's clocks
 * run before its registers are written, VBUS is reported after its reset). Its authors run it on a Pixel 10 Pro Fold. Not
 * run on a phone here.
 */
#ifndef _HAKIOS_LGA_USB_SEQ_H_
#define _HAKIOS_LGA_USB_SEQ_H_

#include <stddef.h>
#include "hakios.lga_usb_port.h"

enum lga_usb_space { LGA_USB_CFG, LGA_USB_DP };

struct lga_usb_hw {
	uint32_t (*rd32)(void *ctx, enum lga_usb_space space, uint32_t off);
	void (*wr32)(void *ctx, enum lga_usb_space space, uint32_t off, uint32_t v);
	/* each NULL when done, else why not */
	const char *(*power)(void *ctx, uint8_t subsystem);
	const char *(*domain)(void *ctx, uint8_t group, uint8_t id);            /* on */
	const char *(*clock)(void *ctx, uint8_t lpcm, uint8_t id, bool running);
	const char *(*reset)(void *ctx, uint8_t lpcm, uint8_t id, bool released);
	void *ctx;
};

static inline void
lga_usb_change(const struct lga_usb_hw *hw, enum lga_usb_space space, uint32_t off, uint32_t clear, uint32_t set)
{
	hw->wr32(hw->ctx, space, off, (hw->rd32(hw->ctx, space, off) & ~clear) | set);
}

/*
 * The power domains stay on whatever fails: the first one is DisplayPort's too, and both are on by default. On failure
 * the clocks and resets this call had got through are put back to stopped and held, last first.
 */
static inline const char *
lga_usb_power_on(const struct lga_usb_hw *hw, const struct lga_usb_port *p)
{
	const uint8_t clocks[] = { p->clk_non_sticky, p->clk_sticky, p->clk_phy_apb };
	const uint8_t resets[] = { p->rst_non_sticky, p->rst_sticky, p->rst_bus, p->rst_phy_apb };
	const unsigned nclocks = sizeof(clocks) / sizeof(clocks[0]), nresets = sizeof(resets) / sizeof(resets[0]);
	unsigned c = 0, r = 0;
	const char *why = hw->power(hw->ctx, p->subsystem);

	if (why == NULL) {
		why = hw->domain(hw->ctx, p->pd_group, p->pd_top);      /* the outer one first */
	}
	if (why == NULL) {
		why = hw->domain(hw->ctx, p->pd_group, p->pd_core);
	}
	if (why == NULL) {
		why = hw->reset(hw->ctx, p->lpcm, p->rst_top_csr, true);
	}
	if (why != NULL) {
		return why;
	}
	lga_usb_change(hw, LGA_USB_CFG, LGA_USB_TOP_CTRL, 0, LGA_USB_TOP_CTRL_USB2ONLY);
	while (why == NULL && c < nclocks) {
		why = hw->clock(hw->ctx, p->lpcm, clocks[c], true);
		c += why == NULL;
	}
	while (why == NULL && r < nresets) {
		why = hw->reset(hw->ctx, p->lpcm, resets[r], true);
		r += why == NULL;
	}
	if (why != NULL) {
		while (r > 0) {
			(void)hw->reset(hw->ctx, p->lpcm, resets[--r], false);
		}
		while (c > 0) {
			(void)hw->clock(hw->ctx, p->lpcm, clocks[--c], false);
		}
	}
	return why;
}

static inline void
lga_usb_phy_stop(const struct lga_usb_hw *hw)
{
	lga_usb_change(hw, LGA_USB_CFG, LGA_USB_CFG21, LGA_USB_CFG21_ENABLE, 0);
}

/* after lga_usb_power_on(), with the controller stopped. On failure the PHY is left disabled, held and without its clock */
static inline const char *
lga_usb_phy_on(const struct lga_usb_hw *hw, const struct lga_usb_port *p)
{
	const char *why;

	lga_usb_phy_stop(hw);
	why = hw->reset(hw->ctx, p->lpcm, p->rst_phy, false);
	if (why == NULL) {
		why = hw->clock(hw->ctx, p->lpcm, p->clk_phy, true);
	}
	if (why != NULL) {
		return why;
	}
	lga_usb_change(hw, LGA_USB_CFG, LGA_USB_CFG21, LGA_USB_CFG21_TX_DIG_BYPASS | LGA_USB_CFG21_REF_SEL_MASK, 0);
	lga_usb_change(hw, LGA_USB_CFG, LGA_USB_CFG19, LGA_USB_CFG19_FB_DIV_MASK, LGA_USB_CFG19_FB_DIV(LGA_USB_PLL_FB_DIV));
	why = hw->reset(hw->ctx, p->lpcm, p->rst_phy, true);
	if (why != NULL) {
		(void)hw->clock(hw->ctx, p->lpcm, p->clk_phy, false);
		return why;
	}
	lga_usb_change(hw, LGA_USB_DP, LGA_USB_DP_PHY_CFG1, 0, LGA_USB_DP_VBUSVALID);
	lga_usb_change(hw, LGA_USB_CFG, LGA_USB_CFG21, 0, LGA_USB_CFG21_ENABLE);
	return NULL;
}

/* what the port's registers say, for the log; reads only, after lga_usb_power_on() */
struct lga_usb_state {
	bool enabled, vbus, usb2_only;
	uint32_t fb_div;
};

static inline struct lga_usb_state
lga_usb_state(const struct lga_usb_hw *hw)
{
	return (struct lga_usb_state){
		.enabled = (hw->rd32(hw->ctx, LGA_USB_CFG, LGA_USB_CFG21) & LGA_USB_CFG21_ENABLE) != 0,
		.vbus = (hw->rd32(hw->ctx, LGA_USB_DP, LGA_USB_DP_PHY_CFG1) & LGA_USB_DP_VBUSVALID) != 0,
		.usb2_only = (hw->rd32(hw->ctx, LGA_USB_CFG, LGA_USB_TOP_CTRL) & LGA_USB_TOP_CTRL_USB2ONLY) != 0,
		.fb_div = (hw->rd32(hw->ctx, LGA_USB_CFG, LGA_USB_CFG19) & LGA_USB_CFG19_FB_DIV_MASK) >> 8,
	};
}

/* what the SMMU does with the controller's memory accesses, from its CR0, CR0ACK and GBPA */
enum lga_usb_smmu { LGA_USB_SMMU_BYPASS, LGA_USB_SMMU_REFUSES, LGA_USB_SMMU_TRANSLATES, LGA_USB_SMMU_CHANGING };

static inline enum lga_usb_smmu
lga_usb_smmu_does(uint32_t cr0, uint32_t cr0ack, uint32_t gbpa)
{
	if ((cr0 ^ cr0ack) & 1u) {
		return LGA_USB_SMMU_CHANGING;
	}
	if (cr0 & 1u) {
		return LGA_USB_SMMU_TRANSLATES;
	}
	return (gbpa & LGA_USB_SMMU_ABORT) ? LGA_USB_SMMU_REFUSES : LGA_USB_SMMU_BYPASS;
}

/* a window for the controller: whole pages inside the boot loader's reservation, below 4 GB (the port's own reach) */
static inline bool
lga_usb_window_ok(uint64_t pa, uint64_t size, uint64_t page)
{
	return page != 0 && size != 0 && pa % page == 0 && size % page == 0 && pa >= LGA_USB_ABL_PA && size <= LGA_USB_ABL_SIZE &&
	       pa - LGA_USB_ABL_PA <= LGA_USB_ABL_SIZE - size;
}

#endif /* _HAKIOS_LGA_USB_SEQ_H_ */
