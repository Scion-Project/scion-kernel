/* What the two files of the Pixel 10's Wi-Fi share: hakios.lga_wifi.c (its steps) and hakios.lga_wifi_phone.c (what the phone has). */
#ifndef _HAKIOS_LGA_WIFI_INTERNAL_H_
#define _HAKIOS_LGA_WIFI_INTERNAL_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.bcm4383.h"

struct lga_wifi_file {
	const uint8_t *data;                    /* NULL: not there */
	uint64_t size;
};

/* what the phone itself has for its radio; all of it read before anything has power, none of it changed after that */
struct lga_wifi_phone {
	uint8_t address[6];
	bool has_address;
	char slot;                              /* 'a', 'b', or 0: nobody said */
	struct lga_wifi_file file[BCM4383_FILES];
	struct lga_wifi_file phy;               /* the PCIe PHY's corrections */
};

/* the boot loader's own tree: the address and the slot. Neither is needed to go on */
void lga_wifi_read_tree(struct lga_wifi_phone *phone);

/*
 * The PHY's corrections, and the radio's files when asked (radio), out of the vendor partition, once the phone's storage is
 * up (waited for). false, said: a file without which the chip must not be started is not there.
 */
bool lga_wifi_read_files(struct lga_wifi_phone *phone, bool radio);

#endif /* _HAKIOS_LGA_WIFI_INTERNAL_H_ */
