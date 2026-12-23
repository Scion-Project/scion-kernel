// SPDX-License-Identifier: MIT-0
/*
 * What the Pixel 10's boot loader says as text in its own device tree (hakios.lga_abl.c finds it): an address, the words of its
 * command line, and which half of the phone's partitions Android runs from. Plain C, no kernel headers: tools/lga-wifi-test.sh.
 */
#ifndef _HAKIOS_LGA_ABL_TEXT_H_
#define _HAKIOS_LGA_ABL_TEXT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * An address of the phone's as its boot loader writes it into /chosen/config ("wlan_mac1" is Wi-Fi's, "bt_addr" Bluetooth's):
 * twelve hexadecimal digits, with a
 * colon between every two or with none, and perhaps a zero byte at the end. Only the maker's own: not a group's, not one that
 * says of itself that it was made up (the locally administered bit), not all zeroes. False, and nothing written, otherwise.
 */
static inline bool
lga_abl_mac(const uint8_t *text, size_t length, uint8_t address[6])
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
 * What a word of a command line says: the bytes after `key` ("name="), up to the next space or the line's end. False: the line
 * has no such word.
 */
static inline bool
lga_abl_word(const uint8_t *line, size_t length, const char *key, const uint8_t **value, size_t *n)
{
	for (size_t at = 0; at < length && line[at] != 0; at++) {
		size_t i = 0, end;

		if (at != 0 && line[at - 1] != ' ') {
			continue;
		}
		while (key[i] != 0 && at + i < length && line[at + i] == (uint8_t)key[i]) {
			i++;
		}
		if (key[i] != 0) {
			continue;
		}
		for (end = at + i; end < length && line[end] != 0 && line[end] != ' '; end++) {
		}
		*value = line + at + i;
		*n = end - (at + i);
		return true;
	}
	return false;
}

/*
 * Which half of the phone's partitions Android runs from: androidboot.slot_suffix=_a on the boot loader's command line, 'a' or
 * 'b'; 0 when it does not say.
 */
static inline char
lga_abl_slot_of(const uint8_t *line, size_t length)
{
	const uint8_t *value;
	size_t n;

	return lga_abl_word(line, length, "androidboot.slot_suffix=_", &value, &n) && n == 1 && (value[0] == 'a' || value[0] == 'b') ?
	    (char)value[0] : 0;
}

#endif /* _HAKIOS_LGA_ABL_TEXT_H_ */
