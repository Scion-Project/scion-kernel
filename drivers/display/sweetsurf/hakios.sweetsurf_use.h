/* SPDX-License-Identifier: MIT-0 */
/*
 * Who is using an IOSurface: the use counts of the IOSurface stand-in. Plain C over words, no kernel: the xnu fork's
 * iokit/Kernel/arm/SweetSurface.cpp calls it from its user client's traps 0 and 1, tools/sweetsurf_use_test.c checks it on a
 * host. Added 23 Dec 2026.
 *
 * Why. A program that fills buffers from a pool (CoreVideo's pixel buffer pools, Core Animation's swap chains) takes a buffer
 * again when IOSurfaceIsInUse says no. iOS 27 answers that from the surface's shared state page with no kernel call: two u32
 * counts at +0x18, one for each category (0, what IOSurfaceIncrementUseCount uses, and 1), "in use" when either is not 0. A
 * process counts its own uses in its own memory and calls the kernel when its count leaves 0 (trap 0: surface id, category)
 * and when it comes back to 0 (trap 1), so the page counts processes. The stand-in answered success and counted nothing:
 * nothing was ever in use, and a pool gave out a buffer that another process still wrote or read. A HEIC's tiles then showed
 * other tiles' pixels: videocodecd was still decoding into a buffer, or the scaler reading it, when it was taken again.
 *
 * A process that dies, or lets the surface go, with a count held gives it back (ssu_drop), or the surface would be in use
 * for ever and its pool would run dry.
 *
 * sweetsurfbook=N (boot argument; read once): the bookkeeping iOS 27 expects of the stand-in and did not get, a sum of
 * SSU_BOOK_*: 1 use counts, 2 attachments taken away again (hakios.sweetsurf_attach.h), 4 a plane's extended pixels passed on
 * (hakios.sweetsurf_extend.h), 8 a surface let go in the two steps iOS 27 does it in (hakios.sweetsurf_ref.h). 0: none, the
 * behaviour before. Without the argument all are on for the Pixel 10. Elsewhere only the last is: its author runs it on an
 * S9+, and nobody has tried the others there yet.
 */
#ifndef HAKIOS_SWEETSURF_USE_H
#define HAKIOS_SWEETSURF_USE_H

#include <stdint.h>

#define SSU_STATE_OFFSET        0x18u   /* where the counts live in the state page */
#define SSU_CATEGORIES          2u

#define SSU_BOOK_USE            1u
#define SSU_BOOK_REMOVE         2u
#define SSU_BOOK_EXTEND         4u
#define SSU_BOOK_RELEASE        8u
#define SSU_BOOK_ALL            (SSU_BOOK_USE | SSU_BOOK_REMOVE | SSU_BOOK_EXTEND | SSU_BOOK_RELEASE)

/* sweetsurfbook= as given (`found`, `value`), or the board's own: all of it when `board_on` */
static inline uint32_t
ssu_book(int found, uint32_t value, int board_on)
{
	return found ? value & SSU_BOOK_ALL : board_on ? SSU_BOOK_ALL : SSU_BOOK_RELEASE;
}

/*
 * One process's count of `category` goes up or down: `held` are its counts (its own lock is held), `page` the surface's, which
 * other processes change at the same time. Returns 0 when there is no such category or nothing to take back.
 */
static inline int
ssu_change(uint32_t held[SSU_CATEGORIES], uint32_t *page, uint64_t category, int up)
{
	if (category >= SSU_CATEGORIES || (!up && held[category] == 0)) {
		return 0;
	}
	held[category] += up ? 1u : ~0u;
	__atomic_fetch_add(&page[category], up ? 1u : ~0u, __ATOMIC_ACQ_REL);
	return 1;
}

/* the process has the surface no more: what it still held is given back */
static inline void
ssu_drop(uint32_t held[SSU_CATEGORIES], uint32_t *page)
{
	for (uint32_t c = 0; c < SSU_CATEGORIES; c++) {
		__atomic_fetch_sub(&page[c], held[c], __ATOMIC_ACQ_REL);
		held[c] = 0;
	}
}

#endif /* HAKIOS_SWEETSURF_USE_H */
