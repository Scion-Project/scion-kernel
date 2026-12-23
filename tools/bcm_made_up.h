// SPDX-License-Identifier: MIT-0
/*
 * What the tests of Broadcom's Bluetooth make up (tools/bcm_link_test.c, tools/lga_bt_test.c): a patch, a phone's own address
 * and the one a chip has from its factory; and the question whether a log has any part of an address.
 */
#ifndef BCM_MADE_UP_H
#define BCM_MADE_UP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint8_t file[1024];
static uint64_t file_size;

/* ---- a patch: three Write_RAM with the description in the first, and Launch_RAM ---- */
static uint32_t
make_file(const char *description)
{
	uint32_t sum = 0;
	size_t at = 0;

	for (unsigned r = 0; r < 3; r++) {
		uint8_t n = (uint8_t)(r == 0 ? 4 + strlen(description) + 1 : 40 + r);

		file[at++] = 0x4c;
		file[at++] = 0xfc;
		file[at++] = n;
		for (unsigned i = 0; i < n; i++) {
			file[at + i] = i < 4 ? (uint8_t)(r * 0x40 >> (8 * i)) : r == 0 ? (uint8_t)description[i - 4] : (uint8_t)(i * 7 + r);
			sum = sum * 31 + file[at + i];
		}
		at += n;
	}
	memcpy(file + at, (const uint8_t[]){ 0x4e, 0xfc, 4, 0xff, 0xff, 0xff, 0xff }, 7);
	file_size = at + 7;
	return sum;
}

static const uint8_t OWN[6] = { 0xe7, 0xd9, 0xcb, 0xbd, 0xaf, 0x9c };           /* HCI's order */
static const uint8_t FACTORY[6] = { 0x5a, 0x6b, 0x7c, 0x8d, 0x9e, 0x3f };
#define DESCRIPTION "BCM4383A3 REL made up for a test"

/* two neighbouring bytes of an address, whatever is between them, in any order: nothing of the kind may be said */
static bool
says_part_of(const char *said, const uint8_t a[6])
{
	static const char *const forms[] = { "%02x:%02x", "%02X:%02X", "%02x%02x", "%02x %02x", "%02x-%02x" };

	for (unsigned i = 0; i < 5; i++) {
		for (unsigned f = 0; f < sizeof(forms) / sizeof(forms[0]); f++) {
			char t[16];

			snprintf(t, sizeof(t), forms[f], a[i], a[i + 1]);
			if (strstr(said, t) != NULL) {
				return true;
			}
			snprintf(t, sizeof(t), forms[f], a[i + 1], a[i]);
			if (strstr(said, t) != NULL) {
				return true;
			}
		}
	}
	return false;
}

#endif /* BCM_MADE_UP_H */
