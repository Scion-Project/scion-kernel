/* SPDX-License-Identifier: MIT-0 */
/*
 * What the Pixel 10's boot loader says of the phone in its own device tree (hakios.lga_abl.c), for the drivers of its radios.
 * Read only. An address is never said, not even in part: neither here nor by who asks. These sleep.
 */
#ifndef _HAKIOS_LGA_ABL_H_
#define _HAKIOS_LGA_ABL_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* the address in /chosen/config `name` ("wlan_mac1", "bt_addr"), first byte first; false: there is none, or not one of the maker's */
bool hakios_lga_abl_address(const char *name, uint8_t address[6]);
/* which half of the partitions Android runs from: 'a', 'b', or 0 when nobody says. lga_wifi_slot=a|b goes before the tree */
char hakios_lga_abl_slot(void);

/*
 * A property as the tree has it: where it lies, for good, and its length. Some of them are the phone's identity: whoever asks for
 * one of those passes it on unread, and says nothing of it, not even its length
 */
bool hakios_lga_abl_property(const char *node, const char *name, const uint8_t **value, uint32_t *length);
/* what the boot loader's command line for Android has after `key` ("androidboot.x=") */
bool hakios_lga_abl_word(const char *key, const uint8_t **value, size_t *length);

#endif /* _HAKIOS_LGA_ABL_H_ */
