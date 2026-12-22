/* SPDX-License-Identifier: MIT-0 */
/*
 * The SMMU in front of the Pixel 10's PCIe ports (inf_smmu, "arm,smmu-v3", 0x35100000 in the stock device tree; stream 0x8000
 * for what is behind either port): whether it lets a chip at memory. The phone's storage and USB go through the same one: it is
 * read here and NEVER written. Registers: Arm IHI 0070, SMMU_CR0, SMMU_CR0ACK, SMMU_GBPA. Used by the drivers of both chips
 * (drivers/wifi/lga, drivers/modem/s5400). Plain C, no kernel headers: tools/lga-wifi-test.sh.
 */
#ifndef _HAKIOS_LGA_PCIE_SMMU_H_
#define _HAKIOS_LGA_PCIE_SMMU_H_

#include <stdbool.h>
#include <stdint.h>

#define LGA_PCIE_SMMU_PA        0x35100000ull
#define LGA_PCIE_SMMU_SIZE      0x1000u
#define LGA_PCIE_SMMU_CR0       0x20u           /* bit 0: it translates */
#define LGA_PCIE_SMMU_CR0ACK    0x24u
#define LGA_PCIE_SMMU_GBPA      0x44u           /* bit 20: what it does not translate is refused; bit 31: being changed */

enum lga_pcie_smmu { LGA_PCIE_SMMU_BYPASS, LGA_PCIE_SMMU_REFUSES, LGA_PCIE_SMMU_TRANSLATES, LGA_PCIE_SMMU_CHANGING };

static inline enum lga_pcie_smmu
lga_pcie_smmu_does(uint32_t cr0, uint32_t cr0ack, uint32_t gbpa)
{
	if (((cr0 ^ cr0ack) & 1u) != 0 || (gbpa & (1u << 31)) != 0) {
		return LGA_PCIE_SMMU_CHANGING;
	}
	if (cr0 & 1u) {
		return LGA_PCIE_SMMU_TRANSLATES;
	}
	return (gbpa & (1u << 20)) != 0 ? LGA_PCIE_SMMU_REFUSES : LGA_PCIE_SMMU_BYPASS;
}

/* a chip may be let at memory only when its addresses go through as they are: anything else ends the run before that */
static inline bool
lga_pcie_smmu_ok(enum lga_pcie_smmu does)
{
	return does == LGA_PCIE_SMMU_BYPASS;
}

#endif /* _HAKIOS_LGA_PCIE_SMMU_H_ */
