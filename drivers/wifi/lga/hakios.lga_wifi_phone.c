/*
 * The Pixel 10's Wi-Fi: what the phone itself has for its radio (hakios.lga_wifi.c uses it). The boot loader's device tree
 * has the phone's address and may say which half of its partitions Android runs from; that half's /vendor has the radio's
 * firmware, its NVRAM, what the law allows by country, and the corrections of the PCIe port's PHY. Everything is read, at run
 * time, from the phone the kernel runs on: nothing of it is in an image or in this repository, and nothing is written back.
 *
 * The address is never said, not even in part. A phone whose boot loader gives none keeps the one in the radio's own memory.
 *
 *   lga_wifi_slot=a|b   which half's files are read, whatever the boot loader says
 *   lga_wifi_phy=0      without the PHY's corrections: its ROM's firmware alone
 */
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/systm.h>
#include <vm/memory_types.h>
#include "hakios.fdt_ro.h"
#include "hakios.lga_pcie_phy_table.h"
#include "hakios.lga_wifi_internal.h"
#include "hakios.lga_wifi_plan.h"
#include "hakios.vendor_file.h"

#define TREE_MOST       (4u << 20)
#define STORAGE_WAIT_S  60
#define PHY_FILE        "/firmware/laguna_pcie_phy_fw.bin"

void
lga_wifi_read_tree(struct lga_wifi_phone *phone)
{
	uint64_t physical = 0;
	const uint8_t *tree, *value;
	uint32_t size, length;
	vm_offset_t page;
	char given[4] = "";

	if (PE_parse_boot_arg_str("lga_wifi_slot", given, sizeof(given)) && (given[0] == 'a' || given[0] == 'b') && given[1] == 0) {
		phone->slot = given[0];
	}
	if (!PE_parse_boot_argn("abl_fdt", &physical, sizeof(physical)) || physical == 0) {
		say("lga_wifi: the loader does not say where the boot loader's tree is (abl_fdt=): the radio keeps its own address\n");
		return;
	}
	/* (as hakios.ufshc.lga.h maps it; the loader keeps XNU out of that memory. Its first page first: how large it is) */
	page = ml_io_map_unmappable((vm_offset_t)trunc_page(physical), PAGE_SIZE, VM_WIMG_DEFAULT);
	size = page == 0 ? 0 : fdt_ro_size((const uint8_t *)page + (physical & PAGE_MASK));
	if (size == 0 || size > TREE_MOST) {
		say("lga_wifi: no tree of the boot loader's at %#llx (%u bytes): the radio keeps its own address\n", physical, size);
		return;
	}
	page = ml_io_map_unmappable((vm_offset_t)trunc_page(physical), round_page((physical & PAGE_MASK) + size), VM_WIMG_DEFAULT);
	if (page == 0) {
		return;
	}
	tree = (const uint8_t *)page + (physical & PAGE_MASK);
	phone->has_address = fdt_ro_property(tree, size, "/chosen/config", "wlan_mac1", &value, &length) &&
	    lga_wifi_mac(value, length, phone->address);
	if (phone->slot == 0 && fdt_ro_property(tree, size, "/chosen", "bootargs", &value, &length)) {
		phone->slot = lga_wifi_slot(value, length);
	}
	say("lga_wifi: the boot loader's tree %s, and %s\n", phone->has_address ? "has the phone's Wi-Fi address" :
	    "HAS NO WI-FI ADDRESS OF THE PHONE'S: the radio keeps its own", phone->slot == 'a' ? "the files are those of slot a" :
	    phone->slot == 'b' ? "the files are those of slot b" : "no slot is named: a is tried, then b (lga_wifi_slot=)");
}

/* `most` bytes at most; `least` at least: a shorter one is not the file it is named as */
static bool
read_one(struct hakios_vendor *vendor, const char *path, uint32_t least, uint32_t most, struct lga_wifi_file *file)
{
	const uint8_t *data;
	uint64_t size;

	if (hakios_vendor_file(vendor, path, most, &data, &size) != 0) {
		return false;
	}
	if (size < least) {
		say("lga_wifi: %s is too short to be what its name says: not used\n", path);
		return false;                           /* (kept: a few bytes, once in a run) */
	}
	file->data = data;
	file->size = size;
	return true;
}

bool
lga_wifi_read_files(struct lga_wifi_phone *phone, bool radio)
{
	struct hakios_vendor *vendor = NULL;
	uint32_t phy = 1;
	unsigned waited = 0;
	bool complete = true;
	int error;

	PE_parse_boot_argn("lga_wifi_phy", &phy, sizeof(phy));
	if (phy == 0 && !radio) {
		return true;
	}
	while ((error = hakios_vendor_open(phone->slot, &vendor)) == ENXIO && waited < STORAGE_WAIT_S) {
		waited++;
		delay_for_interval(1, NSEC_PER_SEC);
	}
	if (error != 0) {
		say("lga_wifi: the phone's vendor partition cannot be read after %u s (%d%s)\n", waited, error,
		    error == ENXIO ? ": no storage; the root has to be on the phone's UFS" : "");
		return !radio;                          /* (without the PHY's corrections the link may still come up) */
	}
	if (phy != 0 && !read_one(vendor, PHY_FILE, LGA_PCIE_PHY_FILE, LGA_PCIE_PHY_FILE, &phone->phy)) {
		say("lga_wifi: without the phone's corrections the PHY runs on its ROM's firmware alone\n");
	}
	for (int i = 0; radio && i < BCM4383_FILES; i++) {
		const struct bcm4383_file *f = &bcm4383_files[i];
		char path[64];

		snprintf(path, sizeof(path), "/firmware/%s", f->vendor);
		if (!read_one(vendor, path, f->least, f->most, &phone->file[i]) && f->needed) {
			say("lga_wifi: THE RADIO IS NOT STARTED WITHOUT %s\n", f->vendor);
			complete = false;
		}
	}
	hakios_vendor_close(vendor);
	return complete;
}
