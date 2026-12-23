/* SPDX-License-Identifier: MIT-0 */
/*
 * Broadcom's Bluetooth on a serial port, the half every phone shares (hakios.bcm_bt*.c): the controller's version, its patch,
 * its working rate and address, then the USB console's "bt", the ttys and the kernel control iOS's bluetoothd opens, and the
 * "bluetooth" registry entry it looks for. A phone's driver (the back end: the Galaxy S9's hakios.bcm4361_bt.c, the Pixel 10's
 * hakios.lga_bt.c) powers its UART and the controller, fills in struct hakios_bcm_bt_port and calls hakios_bcm_bt_run().
 */
#ifndef _HAKIOS_BCM_BT_H_
#define _HAKIOS_BCM_BT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.bcm_link.h"

struct hakios_bcm_bt_port {
	bool whole_layer;                       /* bluetoothd goes through all of hakios.bt_host.h without being asked to (bt_vsc=) */
	struct bcm_link link;                   /* ops, chip, clock48_above, the two address rules; baud: the controller's first */
	bool (*power_on)(void);
	void (*power_off)(const char *why);
	bool (*clear_to_send)(void);            /* CTS, as the UART sees it */
	/* the controller's patch, kept by the back end (it may be asked for twice), and its name for the log; NULL: said why */
	const uint8_t *(*patch)(char *name, size_t cap, uint64_t *size);
	/* the phone's own address in HCI's order and where it is from; false: said why */
	bool (*address)(uint8_t want[6], const char **from);
};

/* how far hakios_bcm_bt_run() goes: the numbers of a back end's own boot argument (1 to 4 are the back end's) */
#define HAKIOS_BCM_BT_VERSION   5       /* the ROM's version */
#define HAKIOS_BCM_BT_PATCH     6       /* ... the patch, and the version again */
#define HAKIOS_BCM_BT_KEEP      7       /* ... the rate raised, the address set, the controller kept for the console and iOS */

/*
 * From a powered controller to `step`. True: the controller is up and in use, and stays powered; false: the steps are done or
 * one failed (said), and the back end switches it off. Once in a run of the kernel; `port` stays.
 */
bool hakios_bcm_bt_run(struct hakios_bcm_bt_port *port, uint32_t step);

#endif /* _HAKIOS_BCM_BT_H_ */
