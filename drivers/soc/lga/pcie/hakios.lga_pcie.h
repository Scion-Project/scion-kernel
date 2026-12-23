/*
 * The Pixel 10's PCIe ports for the drivers of the chips behind them (hakios.lga_pcie.c), the modem's on port 0 or Wi-Fi's on
 * port 1: a port brought up as far as asked, what is behind it once its link is up and its BARs are placed, and the port
 * switched off again.
 */
#ifndef _HAKIOS_LGA_PCIE_H_
#define _HAKIOS_LGA_PCIE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.lga_pcie_smmu.h"
#include "hakios.pci_cfg.h"

struct hakios_lga_pcie_endpoint {
	struct pci_ident ident;
	struct pci_bar bars[PCI_CFG_BARS];      /* addr: the CPU's address too, the window is not translated */
	struct pci_cfg cfg;                     /* its configuration space; one caller at a time */
	uint8_t speed, width;                   /* the link's generation and lanes */
};

struct hakios_lga_pcie_want {
	uint32_t step;                          /* 1 to 5, as lga_pcie= (hakios.lga_pcie.c) */
	bool mastering;                         /* step 5: the endpoint may read and write memory at once; false: its driver says when */
	const void *phy_table;                  /* the phone's own laguna_pcie_phy_fw.bin, or NULL: the PHY's ROM alone */
	size_t phy_table_length;
	uint8_t speed;                          /* the generation the link is trained to at most, or 0: the port's own (hakios.lga_pcie_ports.h) */
};

/*
 * On a thread that may block (a quarter of a second). NULL, or why not, with the port switched off again. A port is brought up
 * by one asker at a time: refused while it is up.
 */
const char *hakios_lga_pcie_bring_up(unsigned port, const struct hakios_lga_pcie_want *want);

/* mastering off, the link stopped, PERST# low, the endpoint's power off, the port's resets held and its domain off */
void hakios_lga_pcie_down(unsigned port);

/* what the SMMU in front of the ports does with a chip's reads and writes now, read and said as `who`'s; it is never written */
enum lga_pcie_smmu hakios_lga_pcie_smmu(const char *who, const char *when);

/* false until the port's endpoint is there with memory decoding on */
bool hakios_lga_pcie_endpoint(unsigned port, struct hakios_lga_pcie_endpoint *ep);

#endif /* _HAKIOS_LGA_PCIE_H_ */
