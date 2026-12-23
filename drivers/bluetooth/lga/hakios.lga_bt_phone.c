/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's Bluetooth: what the phone itself has for its radio (hakios.lga_bt.c uses it). The chip's patch is a file of
 * Android's /vendor, on the half of the partitions Android runs from; the phone's own Bluetooth address is in its boot
 * loader's device tree. Both are read, at run time, from the phone the kernel runs on: neither is in an image or in this
 * repository, and nothing is written back. The address is never said, not even in part, and never made up: a phone whose
 * boot loader gives none does not get this far.
 */
#include <kern/clock.h>
#include <sys/errno.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/systm.h>
#include "hakios.lga_abl.h"
#include "hakios.lga_bt_internal.h"
#include "hakios.lga_bt_plan.h"
#include "hakios.vendor_file.h"

#define STORAGE_WAIT_S  60
#define PATCH_FILE      "/firmware/brcm/BCM.hcd"        /* Google's for the BCM4383A3: 628216 bytes in CP3A.261005.005 */
#define PATCH_MOST      (1u << 20)

static uint8_t address[6];                      /* in HCI's order */
static bool has_address;
static const uint8_t *patch;
static uint64_t patch_size;

bool
lga_bt_read_address(void)
{
	uint8_t written[6];

	if (!has_address && hakios_lga_abl_address("bt_addr", written)) {
		lga_bt_hci_order(written, address);
		has_address = true;
	}
	say("lga_bt: the boot loader's tree %s\n", has_address ? "has the phone's Bluetooth address" :
	    "HAS NO BLUETOOTH ADDRESS OF THE PHONE'S");
	return has_address;
}

bool
lga_bt_address(uint8_t want[6], const char **from)
{
	if (has_address) {
		memcpy(want, address, sizeof(address));
		*from = "the phone's boot loader";
	}
	return has_address;
}

const uint8_t *
lga_bt_patch(char *name, size_t cap, uint64_t *size)
{
	struct hakios_vendor *vendor = NULL;
	unsigned waited = 0;
	int error;

	if (patch == NULL) {
		while ((error = hakios_vendor_open(hakios_lga_abl_slot(), &vendor)) == ENXIO && waited < STORAGE_WAIT_S) {
			waited++;
			delay_for_interval(1, NSEC_PER_SEC);
		}
		if (error == 0) {
			error = hakios_vendor_file(vendor, PATCH_FILE, PATCH_MOST, &patch, &patch_size);
			hakios_vendor_close(vendor);
		}
		if (error != 0) {
			patch = NULL;
			say("lga_bt: no patch from the phone's /vendor%s after %u s (%d%s)\n", PATCH_FILE, waited, error,
			    error == ENXIO ? ": no storage; the root has to be on the phone's UFS" : "");
			return NULL;
		}
	}
	snprintf(name, cap, "/vendor%s", PATCH_FILE);
	*size = patch_size;
	return patch;
}
