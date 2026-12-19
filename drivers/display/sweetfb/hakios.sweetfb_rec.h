/* SPDX-License-Identifier: MIT-0 */
/*
 * The framebuffer stand-in's swap record (IOMobileFramebuffer's SwapEnd, selector 5) across iOS builds. The kernel's
 * iokit/Kernel/arm/SweetFramebuffer.cpp (the xnu fork) reads the record in iOS 27.2's (24B156) shape, 0x6e0 bytes:
 * swap id 0x98, the four layers' IOSurface ids 0x9c, their source rects 0xac and destination rects 0x10c (int x,y,w,h),
 * the enabled-layer mask 0x14c, the brightness flag byte 0x354 and its double 0x35e. iOS 27.3 (24C69) sends 0x830 bytes
 * with the same fields moved: the swap fields 0x40 further in (id 0xd8 .. mask 0x18c) and the brightness 0x60 further
 * in (0x3b4, 0x3be); kern_SwapBegin clears 0x830 bytes at fb + 0x18 and keeps the id at fb + 0xf0, kern_SwapSetLayer
 * writes the ids at fb + 0xf4, the rects at fb + 0x104 and fb + 0x164 and the mask at fb + 0x1a4, kern_SwapSetBrightness
 * the flag at fb + 0x3cc and the double at fb + 0x3d6. Read in 24B156's shape, a 24C69 record has swap id 0 and no
 * layers: phone 1's first 27.3 boot (19 Dec 2026) swapped ~60 frames a second and showed none (black panel).
 *
 * sfr_normalise() gives the kernel the 24B156 shape for both: a record of 24C69's size is rebuilt field by field,
 * everything else (iOS 16's 0x46c, iPadOS 18's 0x514, 24B156's 0x6e0) is copied as it came. Plain C, no kernel and no
 * libc: tools/sweetfb_rec_test.c checks it on a host over synthetic records.
 */
#ifndef HAKIOS_SWEETFB_REC_H
#define HAKIOS_SWEETFB_REC_H

#include <stddef.h>
#include <stdint.h>

#define SFR_SIZE_24B156         0x6e0u  /* iOS 27.2: the shape the kernel reads */
#define SFR_SIZE_24C69          0x830u  /* iOS 27.3 */
#define SFR_SWAP_AT             0x98u   /* 24B156: swap id, surface ids, source rects, destination rects, mask */
#define SFR_SWAP_LEN            0xb8u   /* through the mask (0x14c + 4) */
#define SFR_SWAP_AT_24C69       0xd8u
#define SFR_BRIGHT_SET          0x354u  /* 24B156: the byte SwapSetBrightness sets */
#define SFR_BRIGHT              0x35eu  /* 24B156: its double */
#define SFR_BRIGHT_SET_24C69    0x3b4u
#define SFR_BRIGHT_24C69        0x3beu
#define SFR_OUT_MIN             (SFR_BRIGHT + 8u)       /* the smallest buffer a rebuilt record fits in */

enum { SFR_COPIED = 0, SFR_REBUILT = 1, SFR_REFUSED = -1 };

static inline void
sfr_bytes(uint8_t *dst, const uint8_t *src, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		dst[i] = src[i];
	}
}

/*
 * The record `in` (`insz` bytes, as the caller sent it) into `out` (`outsz` bytes, the kernel's buffer), in 24B156's
 * shape. SFR_REBUILT: a 24C69 record, its fields moved and the rest of `out` zero. SFR_COPIED: any other size, copied as
 * it is (cut at `outsz`, the rest of `out` zero). SFR_REFUSED: `out` is too small for a rebuilt record (nothing written).
 */
static inline int
sfr_normalise(uint8_t *out, size_t outsz, const uint8_t *in, size_t insz)
{
	if (insz == SFR_SIZE_24C69 && outsz < SFR_OUT_MIN) {
		return SFR_REFUSED;
	}
	for (size_t i = 0; i < outsz; i++) {
		out[i] = 0;
	}
	if (insz != SFR_SIZE_24C69) {
		sfr_bytes(out, in, insz < outsz ? insz : outsz);
		return SFR_COPIED;
	}
	sfr_bytes(out + SFR_SWAP_AT, in + SFR_SWAP_AT_24C69, SFR_SWAP_LEN);
	out[SFR_BRIGHT_SET] = in[SFR_BRIGHT_SET_24C69];
	sfr_bytes(out + SFR_BRIGHT, in + SFR_BRIGHT_24C69, 8);
	return SFR_REBUILT;
}

#endif /* HAKIOS_SWEETFB_REC_H */
