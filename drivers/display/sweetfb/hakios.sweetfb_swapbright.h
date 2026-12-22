/* SPDX-License-Identifier: MIT-0 */
/*
 * The brightness in a swap record of iOS 27's display service (IOMobileFramebufferSwapSetBrightness, in 27.2's shape:
 * hakios.sweetfb_rec.h): a "set" byte at 0x354 and a double at 0x35e. Up to 1.0 it is a fraction of the range, above that
 * nits. Taken apart with integers, as the kernel has no floating point. Plain C, used by both phones' display service
 * (SweetFramebuffer.cpp, SweetFramebufferPanel.h); tools/sweetfb_swapbright_test.c runs it on a host.
 */
#ifndef HAKIOS_SWEETFB_SWAPBRIGHT_H
#define HAKIOS_SWEETFB_SWAPBRIGHT_H

#include <stdint.h>
#include <string.h>

#define SFSB_SET        0x354
#define SFSB_VALUE      0x35e
#define SFSB_FLOOR      16              /* of 255: a value misread never leaves the panel black */
#define SFSB_NITS_MIN   5

/* the double's bits; 0 when the record is too short or sets no brightness */
static inline int
sfsb_read(const uint8_t *rec, uint32_t size, uint64_t *bits)
{
	if (size < SFSB_VALUE + sizeof(*bits) || rec[SFSB_SET] == 0) {
		return 0;
	}
	memcpy(bits, rec + SFSB_VALUE, sizeof(*bits));
	return 1;
}

/* the double times 1000, rounded down; 0 for anything negative, not a number, tiny or past 2^40 */
static inline uint64_t
sfsb_milli(uint64_t bits)
{
	int exp = (int)((bits >> 52) & 0x7ff) - 1023;
	uint64_t mant = (bits & ((1ULL << 52) - 1)) | (1ULL << 52);

	if ((bits >> 63) != 0 || exp < -11 || exp >= 40) {
		return 0;
	}
	return (mant * 1000) >> (52 - exp);
}

/* 1: *nits is asked for; 0: *level, SFSB_FLOOR to 255 */
static inline int
sfsb_decode(uint64_t bits, int *level, uint32_t *nits)
{
	uint64_t milli = sfsb_milli(bits);

	if (milli > 1000) {
		*nits = milli / 1000 < SFSB_NITS_MIN ? SFSB_NITS_MIN : (uint32_t)(milli / 1000);
		return 1;
	}
	*level = (int)(milli * 255 / 1000);
	*level = *level < SFSB_FLOOR ? SFSB_FLOOR : *level;
	return 0;
}

#endif /* HAKIOS_SWEETFB_SWAPBRIGHT_H */
