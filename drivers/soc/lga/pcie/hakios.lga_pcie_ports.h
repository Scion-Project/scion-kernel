/*
 * The Tensor G5's two PCIe ports as the Pixel 10 wires them: where each one's registers are, what the CPM calls its
 * power, resets and clocks, which pad is its PERST#, and how its link is to be trained. Facts only, in plain C.
 *
 *   port 0   HSIO_N   the modem (Samsung's Exynos 5400; 144d:a5a5)
 *   port 1   HSIO_S   Wi-Fi (Broadcom's BCM4383: the driver Google's image loads for this phone, bcmdhd4383, says which;
 *            the stock tree does not). Its regulator enable is a pad of its own, and its auxiliary clock is switched by
 *            the secure monitor, not the CPM. The frankel overlay holds it to generation 2 and gives it fewer receive
 *            credits than the tree under it does
 *
 * Sources: the phone's stock device tree (Google's factory image CP3A.261005.005: pcie@c500000, pcie@3c500000, the
 * frankel overlay's two fragments on them, hsion_resets, hsios_resets, the two *_pcie_pd domains); the time from Wi-Fi's
 * regulator enable to its PERST# is the one Google's GPL-2.0 bcmdhd waits. Read on a computer; not yet confirmed on a phone.
 */
#ifndef _HAKIOS_LGA_PCIE_PORTS_H_
#define _HAKIOS_LGA_PCIE_PORTS_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.cpm_msg.h"
#include "hakios.lga_pad.h"

#define LGA_PCIE_PORTS          2
#define LGA_PCIE_SII_SIZE       0x94
#define LGA_PCIE_TOP_SIZE       0xbc
#define LGA_PCIE_DBI_SIZE       0xd00
#define LGA_PCIE_ATU_SIZE       0x1000
#define LGA_PCIE_CFG_SIZE       0x100000u
#define LGA_PCIE_MEM_SIZE       0x1fe00000ull
#define LGA_PCIE_NO_PAD         0xffffffffu
#define LGA_PCIE_NO_CLOCK       0xff

struct lga_pcie_port {
	const char *what;
	uint64_t sii_pa, top_pa, phy_pa, dbi_pa, atu_pa, cfg_pa, mem_pa;        /* phy_pa: the PHY's program RAM */
	uint8_t subsystem;                      /* CPM_SS_*: never switched off here, others live in it */
	uint8_t pd_group, pd_id;                /* the port's own power domain */
	uint8_t lpcm;                           /* the block its resets and clocks are in */
	uint8_t rst_init, rst_power_up, rst_perst, rst_hold_phy;
	uint8_t aux_clock;                      /* by the secure monitor; LGA_PCIE_NO_CLOCK if the port has none */
	uint8_t bank;                           /* enum lga_gpio_bank of the two pads below */
	uint32_t perst_pad;                     /* PERST#: low holds the endpoint in reset */
	uint32_t enable_pad;                    /* the endpoint's regulator enable, high on; LGA_PCIE_NO_PAD if none */
	uint32_t enable_delay_us;               /* from its power to PERST# released */
	uint32_t perst_delay_us;                /* from PERST# released to the link being started */
	uint8_t lanes, max_speed;
	bool eq_off;
	uint32_t rx_data_credits;
};

static const struct lga_pcie_port lga_pcie_ports[LGA_PCIE_PORTS] = {
	{ "the modem", 0x0c500000ull, 0x0c520000ull, 0x0c550000ull, 0x0c800000ull, 0x0cb00000ull, 0x40000000ull, 0x40200000ull,
	  CPM_SS_HSIO_N, CPM_PD_HSIO_N, CPM_PD_HSIO_PCIE, 5, 2, 3, 0, 1, LGA_PCIE_NO_CLOCK,
	  LGA_GPIO_HSION, 2, LGA_PCIE_NO_PAD, 0, 20000, 1, 4, true, 0x51 },
	{ "Wi-Fi", 0x3c500000ull, 0x3c520000ull, 0x3c550000ull, 0x3c800000ull, 0x3cb00000ull, 0x60000000ull, 0x60200000ull,
	  CPM_SS_HSIO_S, CPM_PD_HSIO_S, CPM_PD_HSIO_PCIE, 6, 4, 2, 0, 1, 0x10,
	  LGA_GPIO_HSIOS, 0x0b, 0x0d, 200000, 18000, 1, 2, true, 0x49 },
};

/* the generation a link is trained to at most: the one asked for (the modem's boot ROM only knows the first), never above the port's */
static inline uint8_t
lga_pcie_speed(const struct lga_pcie_port *p, uint8_t asked)
{
	return asked == 0 || asked > p->max_speed ? p->max_speed : asked;
}

#endif /* _HAKIOS_LGA_PCIE_PORTS_H_ */
