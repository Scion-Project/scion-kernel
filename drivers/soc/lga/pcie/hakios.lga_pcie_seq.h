/*
 * A PCIe port of the Tensor G5 from switched off to a trained link and back, in plain C with no kernel headers, so
 * that tools/lga_pcie_test.c runs it against a model of the port on a computer (tools/lga-pcie-test.sh). The driver
 * (hakios.lga_pcie.c) fills in struct lga_pcie_hw with how the registers, the CPM and the pads are reached and calls
 * these in order; each returns NULL when its part is done, else why not as a sentence, having undone its own part:
 *
 *   lga_pcie_power_on()    the subsystem on, PERST# held low, the port's power domain on, three resets released
 *   lga_pcie_phy_start()   the PHY's firmware waited for, corrected if there is a table, accepted, the PHY let go, the
 *                          bus's channel set
 *   (the driver sets the DesignWare core up: dwc_rc_setup(), dwc_rc_tune())
 *   lga_pcie_link_start()  the endpoint's power on if it has a pad for it, PERST# released, the link started
 *   lga_pcie_link_wait()   until the link is up and no longer training
 *   lga_pcie_link_stop()   PERST# low again and the link stopped
 *   lga_pcie_power_off()   the resets held again and the port's power domain off; the subsystem stays on, since
 *                          storage or USB is in it too
 *
 * The PHY's firmware: Google's kernel writes a table of corrections into the PHY's RAM before letting it go. That
 * table is theirs and is not in this repository: a driver that has read the phone's own copy hands it over
 * (hakios.lga_pcie_phy_table.h), and without one the PHY runs on what its ROM copied. Whether the link trains like
 * that is not known; with the table it does on a Pixel 10 Pro (the MIT port of iOS to that phone).
 *
 * Sources: the order of the steps, the waits and the registers are facts read from Google's GPL-2.0 driver for the
 * port (pcie-google.c); none of its code is here. Not yet run on a phone.
 */
#ifndef _HAKIOS_LGA_PCIE_SEQ_H_
#define _HAKIOS_LGA_PCIE_SEQ_H_

#include <stddef.h>
#include "hakios.dwc_pcie.h"
#include "hakios.lga_pcie_phy_table.h"
#include "hakios.lga_pcie_ports.h"
#include "hakios.lga_pcie_regs.h"

#define LGA_PCIE_SRAM_POLLS     10              /* of 100 us: the 1 ms Android gives the PHY's ROM */
#define LGA_PCIE_SRAM_POLL_US   100
#define LGA_PCIE_LINK_POLLS     4800            /* of 10 us: 48 ms, Android's patience */
#define LGA_PCIE_LINK_POLL_US   10

enum lga_pcie_space { LGA_PCIE_TOP, LGA_PCIE_SII };

struct lga_pcie_hw {
	uint32_t (*rd32)(void *ctx, enum lga_pcie_space space, uint32_t off);
	void (*wr32)(void *ctx, enum lga_pcie_space space, uint32_t off, uint32_t v);
	void (*phy_ram)(void *ctx, uint32_t off, uint16_t v);   /* one half-word of the PHY's program RAM */
	/* each NULL when done, else why not */
	const char *(*power)(void *ctx, uint8_t subsystem);
	const char *(*domain)(void *ctx, uint8_t group, uint8_t id, bool on);
	const char *(*reset)(void *ctx, uint8_t lpcm, uint8_t id, bool released);
	const char *(*aux_clock)(void *ctx, uint8_t lpcm, uint8_t id, bool running);
	const char *(*pad)(void *ctx, uint8_t bank, uint32_t pad, bool high);
	void (*wait_us)(void *ctx, uint32_t us);
	void *ctx;
};

static inline void
lga_pcie_set(const struct lga_pcie_hw *hw, uint32_t off, uint32_t clear, uint32_t set)
{
	hw->wr32(hw->ctx, LGA_PCIE_TOP, off, (hw->rd32(hw->ctx, LGA_PCIE_TOP, off) & ~clear) | set);
}

/* the resets held, in the opposite order to their release; what fails here is not said, the first failure was */
static inline void
lga_pcie_hold(const struct lga_pcie_hw *hw, const struct lga_pcie_port *p, unsigned released)
{
	const uint8_t order[] = { p->rst_init, p->rst_power_up, p->rst_perst, p->rst_hold_phy };
	while (released > 0) {
		(void)hw->reset(hw->ctx, p->lpcm, order[--released], false);
	}
}

static inline const char *
lga_pcie_power_on(const struct lga_pcie_hw *hw, const struct lga_pcie_port *p)
{
	const uint8_t order[] = { p->rst_init, p->rst_power_up, p->rst_perst };
	const char *why = hw->power(hw->ctx, p->subsystem);
	if (why) {
		return why;
	}
	/* the endpoint in reset before anything of the port wakes */
	why = hw->pad(hw->ctx, p->bank, p->perst_pad, false);
	if (why) {
		return why;
	}
	if (p->aux_clock != LGA_PCIE_NO_CLOCK) {
		why = hw->aux_clock(hw->ctx, p->lpcm, p->aux_clock, true);
		if (why) {
			return why;
		}
	}
	why = hw->domain(hw->ctx, p->pd_group, p->pd_id, true);
	for (unsigned i = 0; why == NULL && i < 3; i++) {
		why = hw->reset(hw->ctx, p->lpcm, order[i], true);
		if (why) {
			lga_pcie_hold(hw, p, i);
		}
	}
	if (why) {
		(void)hw->domain(hw->ctx, p->pd_group, p->pd_id, false);
		if (p->aux_clock != LGA_PCIE_NO_CLOCK) {
			(void)hw->aux_clock(hw->ctx, p->lpcm, p->aux_clock, false);
		}
	}
	return why;
}

static inline void
lga_pcie_power_off(const struct lga_pcie_hw *hw, const struct lga_pcie_port *p)
{
	lga_pcie_hold(hw, p, 4);
	(void)hw->domain(hw->ctx, p->pd_group, p->pd_id, false);
	if (p->aux_clock != LGA_PCIE_NO_CLOCK) {
		(void)hw->aux_clock(hw->ctx, p->lpcm, p->aux_clock, false);
	}
}

/*
 * After lga_pcie_power_on(). `table` is a file lga_pcie_phy_table_ok() has taken, or NULL. On failure the port is as
 * lga_pcie_power_on() left it.
 */
static inline const char *
lga_pcie_phy_start(const struct lga_pcie_hw *hw, const struct lga_pcie_port *p, const uint8_t *table)
{
	unsigned polls = 0;
	while (!(hw->rd32(hw->ctx, LGA_PCIE_TOP, LGA_PCIE_PHY_STATUS1) & LGA_PCIE_SRAM_INIT_DONE)) {
		if (++polls > LGA_PCIE_SRAM_POLLS) {
			return "the PHY never said its firmware was in its RAM";
		}
		hw->wait_us(hw->ctx, LGA_PCIE_SRAM_POLL_US);
	}
	for (uint32_t row = 0; table != NULL && row < LGA_PCIE_PHY_ROWS; row++) {
		hw->phy_ram(hw->ctx, lga_pcie_phy_row_offset(table, row), lga_pcie_phy_row_value(table, row));
	}
	lga_pcie_set(hw, LGA_PCIE_PHY_CFG1, 0, LGA_PCIE_SRAM_EXT_LD_DONE);
	lga_pcie_set(hw, LGA_PCIE_PHY_CFG1, 0, LGA_PCIE_PG_MODE_EN);
	const char *why = hw->reset(hw->ctx, p->lpcm, p->rst_hold_phy, true);
	if (why) {
		return why;
	}
	/* virtual channel 1 for what the port reads and writes on the SoC's bus; lost at every power-off */
	lga_pcie_set(hw, LGA_PCIE_AXI_QOS, LGA_PCIE_AW_VC_MASK | LGA_PCIE_AR_VC_MASK, LGA_PCIE_VC(1, 1));
	return NULL;
}

static inline void
lga_pcie_link_stop(const struct lga_pcie_hw *hw, const struct lga_pcie_port *p)
{
	(void)hw->pad(hw->ctx, p->bank, p->perst_pad, false);
	lga_pcie_set(hw, LGA_PCIE_CTL_CFG1, LGA_PCIE_LTSSM_ENABLE, 0);
	if (p->enable_pad != LGA_PCIE_NO_PAD) {
		(void)hw->pad(hw->ctx, p->bank, p->enable_pad, false);
	}
}

static inline const char *
lga_pcie_link_start(const struct lga_pcie_hw *hw, const struct lga_pcie_port *p)
{
	const char *why = NULL;
	if (p->enable_pad != LGA_PCIE_NO_PAD) {
		why = hw->pad(hw->ctx, p->bank, p->enable_pad, true);
		hw->wait_us(hw->ctx, p->enable_delay_us);
	}
	if (why == NULL) {
		why = hw->pad(hw->ctx, p->bank, p->perst_pad, true);
	}
	if (why) {
		lga_pcie_link_stop(hw, p);
		return why;
	}
	hw->wait_us(hw->ctx, p->perst_delay_us);
	lga_pcie_set(hw, LGA_PCIE_CTL_CFG1, 0, LGA_PCIE_LTSSM_ENABLE);
	return NULL;
}

/* both layers of the link up, and the core no longer training */
static inline bool
lga_pcie_link_up(const struct lga_pcie_hw *hw, const struct dwc_pcie *core)
{
	return (hw->rd32(hw->ctx, LGA_PCIE_TOP, LGA_PCIE_CTL_STATUS1) & LGA_PCIE_LINKUP) == LGA_PCIE_LINKUP &&
	       !(dwc_dbi_rd(core, DWC_PORT_DEBUG1) & DWC_DEBUG1_IN_TRAINING);
}

/* On failure the link is stopped and PERST# is low again; *ltssm is where the training was when it gave up. */
static inline const char *
lga_pcie_link_wait(const struct lga_pcie_hw *hw, const struct lga_pcie_port *p, const struct dwc_pcie *core, uint8_t *ltssm)
{
	for (unsigned polls = 0; polls <= LGA_PCIE_LINK_POLLS; polls++) {
		if (lga_pcie_link_up(hw, core)) {
			return NULL;
		}
		hw->wait_us(hw->ctx, LGA_PCIE_LINK_POLL_US);
	}
	*ltssm = (uint8_t)LGA_PCIE_LTSSM_STATE(hw->rd32(hw->ctx, LGA_PCIE_TOP, LGA_PCIE_CTL_STATUS1));
	lga_pcie_link_stop(hw, p);
	return "the link never came up";
}

#endif /* _HAKIOS_LGA_PCIE_SEQ_H_ */
