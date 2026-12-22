// SPDX-License-Identifier: MIT-0
/*
 * The BCM4383 (the Pixel 10's Wi-Fi) on a computer (tools/bcm4383-test.sh, under the sanitizers): its RAM looked at through a
 * window of its PCI BAR (wifi/lx/brcmfmac/lx_tcm_window.h) against a model of the chip that shows only the piece its register
 * asks for, and which of the vendor's files each file brcmfmac asks for is (drivers/wifi/brcmfmac/hakios.bcm4383.h). The
 * numbers here are written out, not taken from the headers.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lx_tcm_window.h"
#include "hakios.bcm4383.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

/* a chip whose byte at address a is a mix of a's bits, seen through a BAR of `bar` bytes */
static unsigned long bar;
static unsigned window;
static unsigned register_writes;

static unsigned char
chip(unsigned a)
{
	return (unsigned char)(a ^ a >> 8 ^ a >> 16 ^ a >> 22);
}

/* the way patches/bcm4383/91-tcm-window.patch reads: 0 when what came is the chip's */
static int
look(unsigned address, unsigned length)
{
	int wrong = 0;

	while (length != 0) {
		unsigned want = lx_tcm_window(address, bar), n = lx_tcm_room(address, length, bar);

		if (n == 0 || n > length || (unsigned long)n > bar - (address & (bar - 1))) {
			return -1;
		}
		if (want != window) {
			window = want;
			register_writes++;
		}
		for (unsigned i = 0; i < n; i += 97) {
			unsigned in_bar = (address & (unsigned)(bar - 1)) + i;

			wrong += in_bar >= bar || chip(window + in_bar) != chip(address + i);
		}
		wrong += chip(window + (address & (unsigned)(bar - 1)) + n - 1) != chip(address + n - 1);
		address += n;
		length -= n;
	}
	return wrong;
}

int
main(void)
{
	CHECK(LX_TCM_WINDOW_REG == 0x84, "the window's register");
	CHECK(lx_tcm_bar_ok(0x400000) && lx_tcm_bar_ok(0x1000000) && lx_tcm_bar_ok(0x1000), "BARs of 4 KB, 4 MB and 16 MB");
	CHECK(!lx_tcm_bar_ok(0) && !lx_tcm_bar_ok(0x800) && !lx_tcm_bar_ok(0x600000) && !lx_tcm_bar_ok(0x80000000ul), "no BAR of 0, 2 KB, 6 MB, 2 GB");

	/* its RAM begins at 0x6e0000 and ends at 0x900000: with 4 MB the second window begins at 0x800000 */
	CHECK(lx_tcm_window(0x6e0000, 0x400000) == 0x400000, "the RAM's start is in the window at 4 MB");
	CHECK(lx_tcm_window(0x7fffff, 0x400000) == 0x400000, "... up to its last byte");
	CHECK(lx_tcm_window(0x800000, 0x400000) == 0x800000, "the next begins at 8 MB");
	CHECK(lx_tcm_window(0x8ffffc, 0x1000000) == 0, "16 MB shows all of it from 0");
	CHECK(lx_tcm_room(0x7ffffc, 16, 0x400000) == 4, "4 bytes are left before the edge");
	CHECK(lx_tcm_room(0x800000, 16, 0x400000) == 16, "... and all of them after it");
	CHECK(lx_tcm_window(0x800000, 0x400000) != LX_TCM_WINDOW_NONE, "no window looks like none chosen");

	static const unsigned long bars[] = { 0x1000, 0x10000, 0x400000, 0x1000000 };
	for (unsigned b = 0; b < 4; b++) {
		bar = bars[b];
		window = LX_TCM_WINDOW_NONE;
		register_writes = 0;
		CHECK(look(0x6e0000, 0x220000) == 0, "the whole RAM, byte for byte");
		CHECK(register_writes == (b == 0 ? 0x220 : b == 1 ? 0x22 : b == 2 ? 2 : 1), "the register written once a window");
		srand(4383);
		for (int i = 0; i < 4000; i++) {
			unsigned at = 0x6e0000 + (unsigned)rand() % 0x210000, n = 1 + (unsigned)rand() % 0x4000;

			if (look(at, n) != 0) {
				CHECK(0, "a piece of the RAM from somewhere");
				break;
			}
		}
	}

	/* the PCI identity */
	CHECK(bcm4383_is(0x14e4, 0x4449), "14e4:4449 is it");
	CHECK(!bcm4383_is(0x14e4, 0x4433) && !bcm4383_is(0x144d, 0x4449) && !bcm4383_is(0xffff, 0xffff), "nothing else is");

	/* the files */
	CHECK(bcm4383_file("brcm/brcmfmac4383a3-pcie.bin") == 0 && strcmp(bcm4383_files[0].vendor, "fw_bcmdhd.bin_4383_a3") == 0, "the firmware");
	CHECK(bcm4383_file("brcm/brcmfmac4383a3-pcie.txt") == 1 && strcmp(bcm4383_files[1].vendor, "bcmdhd.cal_4383_a3") == 0, "the NVRAM");
	CHECK(bcm4383_file("brcm/brcmfmac4383a3-pcie.clm_blob") == 2 && strcmp(bcm4383_files[2].vendor, "bcmdhd_clm.blob_4383_a3") == 0, "the CLM");
	CHECK(bcm4383_file("brcmfmac4383a3-pcie.txcap_blob") == 3 && strcmp(bcm4383_files[3].vendor, "bcmdhd_txcap.blob_4383_a3") == 0, "the limits, without a directory");
	CHECK(bcm4383_file("brcm/brcmfmac4383a1-pcie.bin") == -1, "another revision's gets nothing");
	CHECK(bcm4383_file("brcm/brcmfmac4361b2-pcie.bin") == -1, "another chip's gets nothing");
	CHECK(bcm4383_file("brcm/brcmfmac4383a3-pcie.google,lga-frankel.bin") == -1, "a board's own name gets nothing");
	CHECK(bcm4383_file("brcm/brcmfmac4383a3-pcie.sig") == -1 && bcm4383_file("brcm/brcmfmac4383a3-pcie.binx") == -1 &&
	    bcm4383_file("brcm/brcmfmac4383a3-pcie.") == -1 && bcm4383_file("") == -1 && bcm4383_file("brcm/") == -1, "nor does any other");
	/* the sizes seen in Google's image are taken; a file cut short or far too long is not */
	CHECK(bcm4383_file_size_ok(0, 1268401) && bcm4383_file_size_ok(1, 14594) && bcm4383_file_size_ok(2, 24028) && bcm4383_file_size_ok(3, 3035), "the sizes there are");
	CHECK(!bcm4383_file_size_ok(0, 4096) && !bcm4383_file_size_ok(0, 0x220000) && !bcm4383_file_size_ok(1, 0) && !bcm4383_file_size_ok(-1, 14594) &&
	    !bcm4383_file_size_ok(4, 14594), "those that cannot be");
	CHECK(bcm4383_files[0].needed && bcm4383_files[1].needed && bcm4383_files[2].needed && !bcm4383_files[3].needed, "which the chip is not started without");

	printf("bcm4383-test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
