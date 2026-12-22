// SPDX-License-Identifier: MIT-0
/*
 * Broadcom's BCM4383 as a phone's driver has to know it before brcmfmac runs on it: its PCI identity, and which of the
 * vendor's files stands for each file brcmfmac asks for. Facts, in plain C (tools/bcm4383-test.sh).
 *
 * brcmfmac asks for "brcm/brcmfmac4383a3-pcie.<kind>" (and first for a board's own name of each, which nobody has). The
 * vendor's names are those of Google's image for the Pixel 10 (/vendor/firmware, as LineageOS lists them for the phone).
 * Only revision a3 is known: the files are per revision, and none is given to another.
 */
#ifndef _HAKIOS_BCM4383_H_
#define _HAKIOS_BCM4383_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BCM4383_PCI_VENDOR      0x14e4
#define BCM4383_PCI_DEVICE      0x4449
#define BCM4383_NAME            "brcmfmac4383a3-pcie."

struct bcm4383_file {
	const char *asked;                      /* what brcmfmac's name ends with */
	const char *vendor;                     /* the vendor's name for it */
	uint32_t least, most;                   /* a file outside these is not it */
	bool needed;                            /* without it the chip is not started */
};

#define BCM4383_FILES   4

static const struct bcm4383_file bcm4383_files[BCM4383_FILES] = {
	{ "bin", "fw_bcmdhd.bin_4383_a3", 256u << 10, 2u << 20, true },          /* (its RAM is 0x220000 bytes) */
	{ "txt", "bcmdhd.cal_4383_a3", 256, 64u << 10, true },                   /* the NVRAM */
	{ "clm_blob", "bcmdhd_clm.blob_4383_a3", 256, 512u << 10, true },        /* what the law allows, by country */
	{ "txcap_blob", "bcmdhd_txcap.blob_4383_a3", 16, 512u << 10, false },    /* the phone's own limits */
};

static inline bool
bcm4383_is(unsigned vendor, unsigned device)
{
	return vendor == BCM4383_PCI_VENDOR && device == BCM4383_PCI_DEVICE;
}

/* which file brcmfmac means by this name, or -1: only its own names for this chip and revision, a directory before them or not */
static inline int
bcm4383_file(const char *name)
{
	const char *last = name;

	for (const char *p = name; *p != 0; p++) {
		if (*p == '/') {
			last = p + 1;
		}
	}
	for (const char *p = BCM4383_NAME; *p != 0; p++, last++) {
		if (*last != *p) {
			return -1;
		}
	}
	for (int i = 0; i < BCM4383_FILES; i++) {
		const char *a = bcm4383_files[i].asked, *b = last;

		while (*a != 0 && *a == *b) {
			a++;
			b++;
		}
		if (*a == 0 && *b == 0) {
			return i;
		}
	}
	return -1;
}

static inline bool
bcm4383_file_size_ok(int file, uint64_t size)
{
	return file >= 0 && file < BCM4383_FILES && size >= bcm4383_files[file].least && size <= bcm4383_files[file].most;
}

#endif /* _HAKIOS_BCM4383_H_ */
