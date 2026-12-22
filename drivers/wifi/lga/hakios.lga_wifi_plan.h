// SPDX-License-Identifier: MIT-0
/*
 * The Pixel 10's Wi-Fi, what is decided before anything is touched (hakios.lga_wifi.c does it): how far each lga_wifi=N goes,
 * whether the SMMU in front of the port lets the chip at memory, and the phone's own address from the boot loader's tree.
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

/*
 * The phone's Wi-Fi address as its boot loader writes it into /chosen/config "wlan_mac1": twelve hexadecimal digits, with a
 * colon between every two or with none, and perhaps a zero byte at the end. Only the maker's own: not a group's, not one that
 * says of itself that it was made up (the locally administered bit), not all zeroes. False, and nothing written, otherwise.
 */
static inline bool
lga_wifi_mac(const uint8_t *text, size_t length, uint8_t address[6])
{
	uint8_t bytes[6] = { 0 };
	size_t step;

	while (length > 0 && text[length - 1] == 0) {
		length--;
	}
	if (length != 12 && length != 17) {
		return false;
	}
	step = length == 17 ? 3 : 2;
	for (size_t i = 0; i < 6; i++) {
		for (size_t d = 0; d < 2; d++) {
			uint8_t c = text[i * step + d], low = (uint8_t)(c | 0x20), v;

			if (c >= '0' && c <= '9') {
				v = (uint8_t)(c - '0');
			} else if (low >= 'a' && low <= 'f') {
				v = (uint8_t)(low - 'a' + 10);
			} else {
				return false;
			}
			bytes[i] = (uint8_t)(bytes[i] << 4 | v);
		}
		if (step == 3 && i < 5 && text[i * 3 + 2] != ':') {
			return false;
		}
	}
	if ((bytes[0] & 3) != 0 || (bytes[0] | bytes[1] | bytes[2] | bytes[3] | bytes[4] | bytes[5]) == 0) {
		return false;
	}
	for (size_t i = 0; i < 6; i++) {
		address[i] = bytes[i];
	}
	return true;
}

/*
 * Which half of the phone's partitions Android runs from: androidboot.slot_suffix=_a on the boot loader's command line, 'a' or
 * 'b'; 0 when it does not say.
 */
static inline char
lga_wifi_slot(const uint8_t *line, size_t length)
{
	static const char key[] = "androidboot.slot_suffix=_";
	const size_t n = sizeof(key) - 1;

	for (size_t at = 0; at + n < length && line[at] != 0; at++) {
		size_t i = 0;

		if (at != 0 && line[at - 1] != ' ') {
			continue;
		}
		while (i < n && line[at + i] == (uint8_t)key[i]) {
			i++;
		}
		if (i == n && (line[at + n] == 'a' || line[at + n] == 'b') &&
		    (at + n + 1 == length || line[at + n + 1] == ' ' || line[at + n + 1] == 0)) {
			return (char)line[at + n];
		}
	}
	return 0;
}

#endif /* _HAKIOS_LGA_WIFI_PLAN_H_ */
