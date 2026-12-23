/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's boot loader's own device tree: abl_fdt= says where in memory it lies, and the loader keeps XNU out of that
 * memory. Mapped the first time something is asked of it, once, and never written. The tree and the text in it are plain C
 * (hakios.fdt_ro.h, hakios.lga_abl_text.h), run on a computer (tools/lga-wifi-test.sh). Not run on a phone.
 *
 *   lga_wifi_slot=a|b   which half of the partitions the radios' files are from (Wi-Fi's and Bluetooth's), whatever the tree says
 */
#include <kern/locks.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <vm/memory_types.h>
#include "hakios.fdt_ro.h"
#include "hakios.lga_abl.h"
#include "hakios.lga_abl_text.h"

#define TREE_MOST       (4u << 20)

static LCK_GRP_DECLARE(abl_group, "hakios.lga_abl");
static LCK_MTX_DECLARE(abl_lock, &abl_group);
static const uint8_t *tree;                     /* NULL: not there, or not looked for yet */
static uint32_t tree_size;
static bool looked;

static void
look(void)
{
	uint64_t physical = 0;
	vm_offset_t page;
	uint32_t size;

	if (!PE_parse_boot_argn("abl_fdt", &physical, sizeof(physical)) || physical == 0) {
		say("lga_abl: the loader does not say where the boot loader's tree is (abl_fdt=)\n");
		return;
	}
	/* (as hakios.ufshc.lga.h maps it. Its first page first: how large it is) */
	page = ml_io_map_unmappable((vm_offset_t)trunc_page(physical), PAGE_SIZE, VM_WIMG_DEFAULT);
	size = page == 0 ? 0 : fdt_ro_size((const uint8_t *)page + (physical & PAGE_MASK));
	if (size == 0 || size > TREE_MOST) {
		say("lga_abl: no tree of the boot loader's at %#llx (%u bytes)\n", physical, size);
		return;
	}
	page = ml_io_map_unmappable((vm_offset_t)trunc_page(physical), round_page((physical & PAGE_MASK) + size), VM_WIMG_DEFAULT);
	if (page != 0) {
		tree = (const uint8_t *)page + (physical & PAGE_MASK);
		tree_size = size;
	}
}

/* (the mapping stays, so what is found stays) */
static bool
property(const char *node, const char *name, const uint8_t **value, uint32_t *length)
{
	lck_mtx_lock(&abl_lock);
	if (!looked) {
		looked = true;
		look();
	}
	lck_mtx_unlock(&abl_lock);
	return tree != NULL && fdt_ro_property(tree, tree_size, node, name, value, length);
}

bool
hakios_lga_abl_property(const char *node, const char *name, const uint8_t **value, uint32_t *length)
{
	return property(node, name, value, length);
}

bool
hakios_lga_abl_word(const char *key, const uint8_t **value, size_t *length)
{
	const uint8_t *line;
	uint32_t n;

	return property("/chosen", "bootargs", &line, &n) && lga_abl_word(line, n, key, value, length);
}

bool
hakios_lga_abl_address(const char *name, uint8_t address[6])
{
	const uint8_t *value;
	uint32_t length;

	return property("/chosen/config", name, &value, &length) && lga_abl_mac(value, length, address);
}

char
hakios_lga_abl_slot(void)
{
	const uint8_t *value;
	uint32_t length;
	char given[4] = "";

	if (PE_parse_boot_arg_str("lga_wifi_slot", given, sizeof(given)) && (given[0] == 'a' || given[0] == 'b') && given[1] == 0) {
		return given[0];
	}
	return property("/chosen", "bootargs", &value, &length) ? lga_abl_slot_of(value, length) : 0;
}
