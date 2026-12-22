/*
 * The chip's memory through a BAR that may be smaller than it: BAR1 (the PCI device's BAR 2) shows a piece of the chip's
 * address space as large as the BAR, starting at a multiple of that size, which the configuration register at 0x84 chooses.
 * The BCM4383's RAM is 0x6e0000 to 0x900000: a BAR of 4 MB shows it in two pieces, one of 16 MB whole. Plain C, no kernel
 * headers: tools/bcm4383_test.c runs it on a computer (tools/bcm4383-test.sh). brcmfmac's side is
 * patches/bcm4383/91-tcm-window.patch.
 *
 * Fact read from Google's GPL-2.0 bcmdhd (dhd_pcie.c, pcicfg.h), none of whose code is here: the register, and that the
 * window is the address with its low bits (the BAR's size less one) cleared.
 */
#ifndef _LX_TCM_WINDOW_H_
#define _LX_TCM_WINDOW_H_

#define LX_TCM_WINDOW_REG	0x84
#define LX_TCM_WINDOW_NONE	0xffffffffu	/* no window chosen yet (never one: a window's low bits are clear) */

/* a BAR is a power of two; smaller than a page, or not one, is no BAR to look through */
static inline int
lx_tcm_bar_ok(unsigned long size)
{
	return (size >= 0x1000 && size <= 0x40000000ul && (size & (size - 1)) == 0);
}

/* what the register has to hold for this address to be seen */
static inline unsigned
lx_tcm_window(unsigned address, unsigned long size)
{
	return (address & ~(unsigned)(size - 1));
}

/* how many of `length` bytes from this address on are in the same window */
static inline unsigned
lx_tcm_room(unsigned address, unsigned length, unsigned long size)
{
	unsigned long left = size - (address & (size - 1));

	return (length < left ? length : (unsigned)left);
}

#endif
