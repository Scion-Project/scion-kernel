/* SPDX-License-Identifier: MIT-0 */
/*
 * The extended pixels of an IOSurface's plane: room round the picture that a decoder may write and nobody shows. Plain C, no
 * kernel: the xnu fork's iokit/Kernel/arm/SweetSurface.cpp calls it, tools/sweetsurf_extend_test.c checks it on a host.
 * Added 23 Dec 2026.
 *
 * Why. A video decoder writes whole blocks: a 1000x700 picture is coded as 1008x704. Who makes the buffer asks for it with
 * four numbers in each plane's description (IOSurfacePlaneExtendedPixelsOnRight, OnBottom, OnLeft, OnTop), and another
 * process gets them back with the plane (iOS 26 and 27: four u32 at +0x88 of the plane's record, in that order; read from the
 * same record on macOS 27). The stand-in dropped them, so videocodecd's software decoder saw a 1000x700 buffer without an
 * edge, said "Pixel buffer needs to be at least 1008x704", decoded nothing, and the picture stayed empty: every HEIC that is
 * one picture (no tiles) with a side that is no multiple of 8.
 *
 * The numbers are the maker's, and a process with more rights writes by them. So they are passed on only when the whole
 * extended plane lies inside the surface's memory; otherwise the plane has none, as before.
 */
#ifndef HAKIOS_SWEETSURF_EXTEND_H
#define HAKIOS_SWEETSURF_EXTEND_H

#include <stdint.h>

#define SSE_RECORD_OFFSET       0x88u   /* in the plane's record of iOS 26 and 27's lock result */

enum { SSE_RIGHT, SSE_BOTTOM, SSE_LEFT, SSE_TOP, SSE_SIDES };   /* the record's order */

/* a plane in memory: `offset` is where its first shown pixel is */
struct sse_plane {
	uint32_t offset, bytes_per_row, width, height, bytes_per_element, element_width, element_height;
};

/* 1 when the plane with `extended` pixels on its sides keeps to its rows and to the surface's `alloc` bytes */
static inline int
sse_fits(const struct sse_plane *p, const uint32_t extended[SSE_SIDES], uint64_t alloc)
{
	const uint64_t ew = p->element_width, eh = p->element_height, row = p->bytes_per_row;

	if (ew == 0 || eh == 0) {
		return 0;
	}
	/* in 64 bits, from 32-bit numbers: a row's bytes and a column's rows cannot wrap */
	uint64_t left = ((uint64_t)extended[SSE_LEFT] + ew - 1) / ew * p->bytes_per_element;
	uint64_t right = ((uint64_t)p->width + extended[SSE_RIGHT] + ew - 1) / ew * p->bytes_per_element;
	uint64_t above = ((uint64_t)extended[SSE_TOP] + eh - 1) / eh;
	uint64_t below = ((uint64_t)p->height + extended[SSE_BOTTOM] + eh - 1) / eh;
	if (row == 0 || left > row || right > row - left || above > p->offset / row || below > alloc / row + 1) {
		return 0;
	}
	return above * row + left <= p->offset && (below == 0 || p->offset + (below - 1) * row + right <= alloc);
}

#endif /* HAKIOS_SWEETSURF_EXTEND_H */
