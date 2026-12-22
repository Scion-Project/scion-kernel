/* SPDX-License-Identifier: MIT-0 */
/*
 * What the Pixel 10's boot loader says of the phone in its own device tree (hakios.lga_abl.c), for the drivers of its radios.
 * Read only. An address is never said, not even in part: neither here nor by who asks. These sleep.
 */
#ifndef _HAKIOS_LGA_ABL_H_
#define _HAKIOS_LGA_ABL_H_

#include <stdbool.h>
#include <stdint.h>

/* the address in /chosen/config `name` ("wlan_mac1", "bt_addr"), first byte first; false: there is none, or not one of the maker's */
bool hakios_lga_abl_address(const char *name, uint8_t address[6]);
/* which half of the partitions Android runs from: 'a', 'b', or 0 when nobody says. lga_wifi_slot=a|b goes before the tree */
char hakios_lga_abl_slot(void);

#endif /* _HAKIOS_LGA_ABL_H_ */
