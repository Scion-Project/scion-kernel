// SPDX-License-Identifier: MIT-0
/*
 * The Pixel 10's Wi-Fi, what is decided before anything is touched (hakios.lga_wifi.c does it): how far each lga_wifi=N goes,
 * and whether the SMMU in front of the port lets the chip at memory.
 * Plain C, no kernel headers: tools/lga-wifi-test.sh.
 */
#ifndef _HAKIOS_LGA_WIFI_PLAN_H_
#define _HAKIOS_LGA_WIFI_PLAN_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LGA_WIFI_PORT           1
#define LGA_WIFI_STEPS          5

struct lga_wifi_plan {
	uint32_t pcie;                          /* how far the port is brought up (lga_pcie='s steps) */
	uint32_t driver;                        /* how far brcmfmac goes (brcmfmac='s steps); 0: not started */
	bool files;                             /* the radio's files are needed: read before anything has power */
	bool dma;                               /* the chip will read and write memory */
	bool station;                           /* something has to offer a station, else it failed */
	bool ios;                               /* en0 is made: iOS has the radio */
};

/* lga_wifi=N; false: no such step, and nothing is done */
static inline bool
lga_wifi_plan(uint32_t step, struct lga_wifi_plan *plan)
{
	static const struct lga_wifi_plan plans[LGA_WIFI_STEPS] = {
		{ .pcie = 1 },
		{ .pcie = 5, .driver = 1 },
		{ .pcie = 5, .driver = 3, .files = true, .dma = true },
		{ .pcie = 5, .driver = 7, .files = true, .dma = true, .station = true },
		{ .pcie = 5, .driver = 8, .files = true, .dma = true, .station = true, .ios = true },
	};

	if (step < 1 || step > LGA_WIFI_STEPS) {
		return false;
	}
	*plan = plans[step - 1];
	return true;
}

/*
 * The SMMU in front of the port (inf_smmu, "arm,smmu-v3", stream 0x8000 for what is behind port 1). The phone's storage and
 * USB go through the same one: it is read here and NEVER written. Registers: Arm IHI 0070, SMMU_CR0, SMMU_CR0ACK, SMMU_GBPA.
 */
#define LGA_WIFI_SMMU_PA        0x35100000ull
#define LGA_WIFI_SMMU_SIZE      0x1000u
#define LGA_WIFI_SMMU_CR0       0x20u           /* bit 0: it translates */
#define LGA_WIFI_SMMU_CR0ACK    0x24u
#define LGA_WIFI_SMMU_GBPA      0x44u           /* bit 20: what it does not translate is refused; bit 31: being changed */

enum lga_wifi_smmu { LGA_WIFI_SMMU_BYPASS, LGA_WIFI_SMMU_REFUSES, LGA_WIFI_SMMU_TRANSLATES, LGA_WIFI_SMMU_CHANGING };

static inline enum lga_wifi_smmu
lga_wifi_smmu_does(uint32_t cr0, uint32_t cr0ack, uint32_t gbpa)
{
	if (((cr0 ^ cr0ack) & 1u) != 0 || (gbpa & (1u << 31)) != 0) {
		return LGA_WIFI_SMMU_CHANGING;
	}
	if (cr0 & 1u) {
		return LGA_WIFI_SMMU_TRANSLATES;
	}
	return (gbpa & (1u << 20)) != 0 ? LGA_WIFI_SMMU_REFUSES : LGA_WIFI_SMMU_BYPASS;
}

/* a chip may be let at memory only when its addresses go through as they are: anything else ends the run before that */
static inline bool
lga_wifi_smmu_ok(enum lga_wifi_smmu does)
{
	return does == LGA_WIFI_SMMU_BYPASS;
}

#endif /* _HAKIOS_LGA_WIFI_PLAN_H_ */
