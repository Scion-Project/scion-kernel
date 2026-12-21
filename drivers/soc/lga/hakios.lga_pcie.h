/*
 * What is behind a PCIe port of the Pixel 10 once hakios.lga_pcie.c has brought its link up and placed the
 * endpoint's BARs (lga_pcie=5): for the driver of the chip there, the modem's on port 0 or Wi-Fi's on port 1.
 */
#ifndef _HAKIOS_LGA_PCIE_H_
#define _HAKIOS_LGA_PCIE_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.pci_cfg.h"

struct hakios_lga_pcie_endpoint {
	struct pci_ident ident;
	struct pci_bar bars[PCI_CFG_BARS];      /* addr: the CPU's address too, the window is not translated */
	struct pci_cfg cfg;                     /* its configuration space; one caller at a time */
	uint8_t speed, width;                   /* the link's generation and lanes */
};

/* false until the port's endpoint is there with memory decoding and mastering on */
bool hakios_lga_pcie_endpoint(unsigned port, struct hakios_lga_pcie_endpoint *ep);

#endif /* _HAKIOS_LGA_PCIE_H_ */
