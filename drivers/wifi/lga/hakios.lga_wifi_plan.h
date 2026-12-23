// SPDX-License-Identifier: MIT-0
/*
 * The Pixel 10's Wi-Fi, what is decided before anything is touched (hakios.lga_wifi.c does it): how far each lga_wifi=N goes.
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

#endif /* _HAKIOS_LGA_WIFI_PLAN_H_ */
