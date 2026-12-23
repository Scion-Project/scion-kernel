/* SPDX-License-Identifier: MIT-0 */
/*
 * Host test of drivers/display/sweetsurf/hakios.sweetsurf_extend.h: which extended pixels of a plane are passed on. The planes
 * of a real buffer (macOS 27, 1000x700 '420f' with 16, 8, 2 and 4 extended pixels) fit; one byte less memory, one more pixel
 * on any side, and numbers that wrap 32 bits do not.
 */
#include <stdio.h>
#include <string.h>

#include "../drivers/display/sweetsurf/hakios.sweetsurf_extend.h"

static int failures;

#define CHECK(c, what) do { if (!(c)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, what); } } while (0)

/* the plane's memory walked pixel by pixel, as a writer would (element 1x1) */
static int
walk(const struct sse_plane *p, const uint32_t e[SSE_SIDES], uint64_t alloc)
{
	for (int64_t y = -(int64_t)e[SSE_TOP]; y < (int64_t)p->height + e[SSE_BOTTOM]; y++) {
		int64_t first = p->offset + y * p->bytes_per_row - (int64_t)e[SSE_LEFT] * p->bytes_per_element;
		int64_t end = p->offset + y * p->bytes_per_row + ((int64_t)p->width + e[SSE_RIGHT]) * p->bytes_per_element;
		if (first < 0 || end > (int64_t)alloc || end - first > p->bytes_per_row) {
			return 0;
		}
	}
	return 1;
}

int
main(void)
{
	const struct sse_plane luma = { 2624, 1024, 1000, 700, 1, 1, 1 }, chroma = { 731200, 1024, 500, 350, 2, 1, 1 };
	const uint32_t e[SSE_SIDES] = { 8, 4, 16, 2 }, half[SSE_SIDES] = { 4, 2, 8, 1 }, none[SSE_SIDES] = { 0, 0, 0, 0 };
	const uint64_t alloc = 1094864;

	CHECK(SSE_RECORD_OFFSET == 0x88 && SSE_RIGHT == 0 && SSE_BOTTOM == 1 && SSE_LEFT == 2 && SSE_TOP == 3, "the record's order");
	CHECK(sse_fits(&luma, e, alloc) && sse_fits(&chroma, half, alloc), "a real buffer's planes");
	CHECK(sse_fits(&luma, none, alloc), "none asked for");
	for (int side = 0; side < SSE_SIDES; side++) {
		uint32_t more[SSE_SIDES];
		memcpy(more, e, sizeof(more));
		more[side] = side == SSE_BOTTOM ? 1000 : side == SSE_TOP ? 3 : more[side] + 1;
		CHECK(!sse_fits(&luma, more, alloc), "one side too far");
		more[side] = 0xffffffffu;
		CHECK(!sse_fits(&luma, more, alloc), "a side that wraps 32 bits");
	}

	/* a decoder's plane: 1000x700 in rows of 1024, coded 1008x704; the last row need not be a whole one */
	const struct sse_plane coded = { 0, 1024, 1000, 700, 1, 1, 1 };
	const uint32_t blocks[SSE_SIDES] = { 8, 4, 0, 0 };
	CHECK(sse_fits(&coded, blocks, 703 * 1024 + 1008) && !sse_fits(&coded, blocks, 703 * 1024 + 1007), "the last byte counts");

	/* elements of 4x4 pixels: a part of one takes the whole */
	const struct sse_plane tiled = { 0, 64, 13, 13, 16, 4, 4 };
	const uint32_t three[SSE_SIDES] = { 3, 3, 0, 0 }, four[SSE_SIDES] = { 4, 0, 0, 0 };
	CHECK(sse_fits(&tiled, three, 256) && !sse_fits(&tiled, four, 4096), "elements of several pixels");
	const struct sse_plane broken = { 0, 64, 13, 13, 16, 0, 4 };
	CHECK(!sse_fits(&broken, none, 4096), "an element without a width");
	const struct sse_plane flat = { 0, 0, 0, 0, 1, 1, 1 };
	CHECK(!sse_fits(&flat, none, 4096), "rows of no bytes");

	/* small planes, every combination, against the walk */
	for (uint32_t n = 0; n < 4 * 4 * 4 * 4 * 24; n++) {
		const uint32_t x[SSE_SIDES] = { n & 3, n >> 2 & 3, n >> 4 & 3, n >> 6 & 3 };
		const struct sse_plane p = { n >> 8, 8, 3, 2, 2, 1, 1 };
		for (uint64_t a = 22; a < 64; a++) {
			CHECK(sse_fits(&p, x, a) == walk(&p, x, a), "as the walk says");
		}
	}

	if (failures) {
		printf("sweetsurf_extend_test: %d FAILED\n", failures);
		return 1;
	}
	printf("sweetsurf_extend_test: OK\n");
	return 0;
}
