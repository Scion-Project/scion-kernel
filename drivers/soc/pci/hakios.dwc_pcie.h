/*
 * What every root complex built on Synopsys's DesignWare PCIe core does the same way, in plain C with no kernel
 * headers, so that tools/pci_dwc_test.c runs it against a model of the core on a computer (tools/pci-dwc-test.sh). It
 * keeps no state of its own and says nothing. A SoC's driver (the glue: power, resets, the PHY, starting the link and
 * saying whether it is up) fills in struct dwc_pcie with how its registers are reached and where its windows are, and
 * calls these in order:
 *
 *   dwc_rc_setup()     the root port made a bridge to bus 1: its class, its bus numbers, memory and mastering on, the
 *                      number of lanes and the highest speed to train to
 *   dwc_rc_tune()      what a phone's tree may ask for besides: equalization off, the receive queue's data credits
 *   (the glue starts the link and waits for it)
 *   dwc_link_now()     the speed and width the link came up at
 *   dwc_retrain()      asks for a retrain; the glue waits with dwc_link_training()
 *   dwc_map_cfg()      the configuration window aimed at one function; the glue then reads and writes the window
 *   dwc_map_mem()      the memory window opened, CPU address = bus address
 *
 * Two outbound regions of the iATU are used: 0 for configuration requests, 1 for memory. Both layouts of the iATU are
 * handled (hakios.dwc_pcie_regs.h); the glue says which it has.
 *
 * Sources: the PCI Express Base Specification for the header and the capability; the core's register layout as
 * hakios.dwc_pcie_regs.h says. Written for Scion; no driver's code was taken. Not yet run on a phone.
 */
#ifndef _HAKIOS_DWC_PCIE_H_
#define _HAKIOS_DWC_PCIE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.dwc_pcie_regs.h"
#include "hakios.pci_cfg.h"

enum dwc_space { DWC_DBI, DWC_ATU };            /* DWC_ATU is only asked for when the iATU is unrolled */

struct dwc_pcie {
	uint32_t (*rd32)(void *ctx, enum dwc_space space, uint32_t off);
	void (*wr32)(void *ctx, enum dwc_space space, uint32_t off, uint32_t v);
	void (*wait_us)(void *ctx, uint32_t us);        /* may be NULL: then nothing is waited for */
	void *ctx;
	bool atu_unroll;
	uint64_t cfg_base;                              /* the window configuration requests go through */
	uint32_t cfg_size;
	uint64_t mem_base, mem_size;                    /* the window the endpoint's BARs are placed in */
	uint8_t lanes, max_speed;                       /* 1, 2, 4 or 8; the generation, 1 to 4 */
};

#define DWC_ATU_REGION_CFG      0
#define DWC_ATU_REGION_MEM      1
#define DWC_ATU_ENABLE_TRIES    5                   /* the core takes the enable a little later than the write */
#define DWC_ATU_ENABLE_WAIT_US  9000

static inline uint32_t
dwc_dbi_rd(const struct dwc_pcie *p, uint32_t off)
{
	return p->rd32(p->ctx, DWC_DBI, off);
}

static inline void
dwc_dbi_wr(const struct dwc_pcie *p, uint32_t off, uint32_t v)
{
	p->wr32(p->ctx, DWC_DBI, off, v);
}

/* the root port's own header as a struct pci_cfg, so that the capability walk is the one every function gets */
static inline uint32_t
dwc_own_rd32(void *ctx, uint16_t off)
{
	return dwc_dbi_rd((const struct dwc_pcie *)ctx, off);
}

static inline void
dwc_own_wr32(void *ctx, uint16_t off, uint32_t v)
{
	dwc_dbi_wr((const struct dwc_pcie *)ctx, off, v);
}

static inline struct pci_cfg
dwc_own_cfg(const struct dwc_pcie *p)
{
	return (struct pci_cfg){ dwc_own_rd32, dwc_own_wr32, (void *)(uintptr_t)p };
}

static inline bool
dwc_params_ok(const struct dwc_pcie *p)
{
	bool lanes = p->lanes == 1 || p->lanes == 2 || p->lanes == 4 || p->lanes == 8;
	return lanes && p->max_speed >= 1 && p->max_speed <= 4 && p->cfg_size >= 0x1000 && p->mem_size != 0 &&
	       p->cfg_base + p->cfg_size > p->cfg_base && p->mem_base + p->mem_size > p->mem_base;
}

/* False, with nothing written, if the parameters make no sense or the root port has no PCI Express capability. */
static inline bool
dwc_rc_setup(const struct dwc_pcie *p)
{
	struct pci_cfg own = dwc_own_cfg(p);
	uint8_t exp = dwc_params_ok(p) ? pci_cfg_find_cap(&own, PCI_CAP_EXPRESS) : 0;
	if (!exp) {
		return false;
	}
	uint32_t misc = dwc_dbi_rd(p, DWC_MISC_CONTROL_1);
	dwc_dbi_wr(p, DWC_MISC_CONTROL_1, misc | DWC_DBI_RO_WR_EN);
	/* a PCI-to-PCI bridge (class 06 04 00), whatever the core was built to say */
	dwc_dbi_wr(p, PCI_CFG_CLASS, (dwc_dbi_rd(p, PCI_CFG_CLASS) & 0xff) | (0x060400u << 8));
	/* the highest speed the port admits to, so that the endpoint is not offered more */
	dwc_dbi_wr(p, exp + DWC_EXP_LNKCAP, (dwc_dbi_rd(p, exp + DWC_EXP_LNKCAP) & ~0xfu) | p->max_speed);
	dwc_dbi_wr(p, DWC_MISC_CONTROL_1, misc & ~DWC_DBI_RO_WR_EN);

	dwc_dbi_wr(p, exp + DWC_EXP_LNKCTL2, (dwc_dbi_rd(p, exp + DWC_EXP_LNKCTL2) & ~0xfu) | p->max_speed);
	dwc_dbi_wr(p, DWC_PORT_LINK_CTRL,
	    (dwc_dbi_rd(p, DWC_PORT_LINK_CTRL) & ~DWC_PORT_LINK_MODE_MASK) | DWC_PORT_LINK_MODE(p->lanes) | DWC_PORT_LINK_DLL_EN);
	dwc_dbi_wr(p, DWC_LINK_WIDTH_SPEED_CTRL,
	    (dwc_dbi_rd(p, DWC_LINK_WIDTH_SPEED_CTRL) & ~DWC_NUM_LANES_MASK) | DWC_NUM_LANES(p->lanes) | DWC_SPEED_CHANGE);
	/* primary bus 0, secondary 1, subordinate 1: one endpoint right below the port */
	dwc_dbi_wr(p, 0x18, (dwc_dbi_rd(p, 0x18) & 0xff000000u) | 0x00010100u);
	pci_cfg_command(&own, true, true);
	return true;
}

/* eq_off: no equalization at generation 3 and 4; rx_data_credits: the posted receive queue's, 0 to leave them */
static inline void
dwc_rc_tune(const struct dwc_pcie *p, bool eq_off, uint32_t rx_data_credits)
{
	if (eq_off) {
		dwc_dbi_wr(p, DWC_GEN3_RELATED, dwc_dbi_rd(p, DWC_GEN3_RELATED) | DWC_GEN3_EQ_DISABLE);
	}
	if (rx_data_credits) {
		dwc_dbi_wr(p, DWC_VC0_P_RX_Q_CTRL, (dwc_dbi_rd(p, DWC_VC0_P_RX_Q_CTRL) & ~DWC_VC0_P_DATA_CREDIT_MASK) |
		    (rx_data_credits & DWC_VC0_P_DATA_CREDIT_MASK));
	}
}

/* the speed (generation) and width (lanes) the link has now; false if the port has no PCI Express capability */
static inline bool
dwc_link_now(const struct dwc_pcie *p, uint8_t *speed, uint8_t *width)
{
	struct pci_cfg own = dwc_own_cfg(p);
	uint8_t exp = pci_cfg_find_cap(&own, PCI_CAP_EXPRESS);
	if (!exp) {
		return false;
	}
	uint32_t w = dwc_dbi_rd(p, exp + DWC_EXP_LNKCTL);
	*speed = (uint8_t)DWC_EXP_LNKSTA_SPEED(w);
	*width = (uint8_t)DWC_EXP_LNKSTA_WIDTH(w);
	return true;
}

static inline bool
dwc_link_training(const struct dwc_pcie *p)
{
	struct pci_cfg own = dwc_own_cfg(p);
	uint8_t exp = pci_cfg_find_cap(&own, PCI_CAP_EXPRESS);
	return exp && (dwc_dbi_rd(p, exp + DWC_EXP_LNKCTL) & DWC_EXP_LNKSTA_TRAINING);
}

static inline bool
dwc_retrain(const struct dwc_pcie *p)
{
	struct pci_cfg own = dwc_own_cfg(p);
	uint8_t exp = pci_cfg_find_cap(&own, PCI_CAP_EXPRESS);
	if (!exp) {
		return false;
	}
	/* the upper half is LNKSTA, whose set bits clear when written back: written as zeroes */
	dwc_dbi_wr(p, exp + DWC_EXP_LNKCTL, (dwc_dbi_rd(p, exp + DWC_EXP_LNKCTL) & 0xffff) | DWC_EXP_LNKCTL_RETRAIN);
	return true;
}

static inline uint32_t
dwc_atu_rd(const struct dwc_pcie *p, unsigned region, uint32_t reg)
{
	if (p->atu_unroll) {
		return p->rd32(p->ctx, DWC_ATU, region * DWC_ATU_UNROLL_REGION + reg);
	}
	dwc_dbi_wr(p, DWC_ATU_VIEWPORT, region);
	return dwc_dbi_rd(p, DWC_ATU_VIEWPORT_REGS + reg);
}

static inline void
dwc_atu_wr(const struct dwc_pcie *p, unsigned region, uint32_t reg, uint32_t v)
{
	if (p->atu_unroll) {
		p->wr32(p->ctx, DWC_ATU, region * DWC_ATU_UNROLL_REGION + reg, v);
		return;
	}
	dwc_dbi_wr(p, DWC_ATU_VIEWPORT, region);
	dwc_dbi_wr(p, DWC_ATU_VIEWPORT_REGS + reg, v);
}

/* One outbound region: CPU addresses [base, base + size) become requests of `type` at `target`. False if the core
 * never shows the region enabled. */
static inline bool
dwc_atu_outbound(const struct dwc_pcie *p, unsigned region, uint32_t type, uint64_t base, uint64_t size, uint64_t target)
{
	dwc_atu_wr(p, region, DWC_ATU_CTRL2, 0);        /* off while it is changed */
	dwc_atu_wr(p, region, DWC_ATU_LOWER_BASE, (uint32_t)base);
	dwc_atu_wr(p, region, DWC_ATU_UPPER_BASE, (uint32_t)(base >> 32));
	dwc_atu_wr(p, region, DWC_ATU_LIMIT, (uint32_t)(base + size - 1));
	dwc_atu_wr(p, region, DWC_ATU_LOWER_TARGET, (uint32_t)target);
	dwc_atu_wr(p, region, DWC_ATU_UPPER_TARGET, (uint32_t)(target >> 32));
	dwc_atu_wr(p, region, DWC_ATU_CTRL1, type);
	dwc_atu_wr(p, region, DWC_ATU_CTRL2, DWC_ATU_ENABLE);
	for (int i = 0; i < DWC_ATU_ENABLE_TRIES; i++) {
		if (dwc_atu_rd(p, region, DWC_ATU_CTRL2) & DWC_ATU_ENABLE) {
			return true;
		}
		if (p->wait_us) {
			p->wait_us(p->ctx, DWC_ATU_ENABLE_WAIT_US);
		}
	}
	return false;
}

/*
 * The configuration window aimed at bus:dev.fn. Bus 0 is the root port itself (its header is DBI, not the window) and
 * is refused; bus 1 is reached with type 0 requests, anything further with type 1. A region's limit register holds 32
 * bits, so a window that crosses a 4 GB boundary is refused.
 */
static inline bool
dwc_map_cfg(const struct dwc_pcie *p, uint8_t bus, uint8_t dev, uint8_t fn)
{
	if (bus == 0 || dev > 31 || fn > 7 || !dwc_params_ok(p) ||
	    (p->cfg_base >> 32) != ((p->cfg_base + p->cfg_size - 1) >> 32)) {
		return false;
	}
	return dwc_atu_outbound(p, DWC_ATU_REGION_CFG, bus == 1 ? DWC_ATU_TYPE_CFG0 : DWC_ATU_TYPE_CFG1,
	    p->cfg_base, p->cfg_size, DWC_CFG_TARGET(bus, dev, fn));
}

/* the memory window, CPU address = bus address; it may not overlap the configuration window */
static inline bool
dwc_map_mem(const struct dwc_pcie *p)
{
	if (!dwc_params_ok(p) || (p->mem_base >> 32) != ((p->mem_base + p->mem_size - 1) >> 32) ||
	    (p->mem_base < p->cfg_base + p->cfg_size && p->cfg_base < p->mem_base + p->mem_size)) {
		return false;
	}
	return dwc_atu_outbound(p, DWC_ATU_REGION_MEM, DWC_ATU_TYPE_MEM, p->mem_base, p->mem_size, p->mem_base);
}

#endif /* _HAKIOS_DWC_PCIE_H_ */
