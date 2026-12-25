/* SPDX-License-Identifier: MIT-0 */
/*
 * Host test of drivers/display/sweetsurf/hakios.sweetsurf_use.h, the IOSurface stand-in's use counts: a surface is in use while
 * any process holds a count in any category, another process's counts are not touched, a process that goes gives back what it
 * held, and the boot argument. in_use() reads the page as iOS 27's IOSurfaceIsInUse does: one u64 at +0x18, not 0.
 */
#include <stdio.h>
#include <string.h>

#include "../drivers/display/sweetsurf/hakios.sweetsurf_use.h"

static int failures;

#define CHECK(c, what) do { if (!(c)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, what); } } while (0)

static uint32_t state[16];      /* the head of a state page */

static uint32_t *
counts(void)
{
	return state + SSU_STATE_OFFSET / 4;
}

static int
in_use(void)
{
	uint64_t v;
	memcpy(&v, (const char *)state + 0x18, 8);
	return v != 0;
}

/* IOSurfaceIsInUseForCategory: category 0 is the low half */
static int
in_use_for(uint32_t category)
{
	uint64_t v;
	memcpy(&v, (const char *)state + 0x18, 8);
	return (uint32_t)(category ? v >> 32 : v) != 0;
}

int
main(void)
{
	uint32_t app[2] = { 0, 0 }, decoder[2] = { 0, 0 };

	CHECK(!in_use(), "a new surface is free");
	CHECK(ssu_change(app, counts(), 0, 1) && in_use(), "the app uses it");
	CHECK(ssu_change(decoder, counts(), 0, 1) && counts()[0] == 2, "the decoder too");
	CHECK(ssu_change(app, counts(), 0, 0) && in_use(), "the app is done, the decoder is not: still in use");
	CHECK(!ssu_change(app, counts(), 0, 0) && in_use(), "the app cannot give back the decoder's count");
	CHECK(ssu_change(decoder, counts(), 0, 0) && !in_use(), "both are done: free");

	CHECK(ssu_change(app, counts(), 1, 1) && in_use() && in_use_for(1) && !in_use_for(0), "category 1 alone");
	CHECK(ssu_change(decoder, counts(), 0, 1) && in_use_for(0), "and category 0");
	CHECK(ssu_change(app, counts(), 1, 0) && !in_use_for(1) && in_use_for(0), "category 1 given back");
	CHECK(!ssu_change(app, counts(), 2, 1) && !ssu_change(app, counts(), 1ull << 32, 1), "there is no third category");

	/* the decoder dies with a count of each kind; the app's stays */
	ssu_change(decoder, counts(), 1, 1);
	ssu_change(app, counts(), 0, 1);
	ssu_drop(decoder, counts());
	CHECK(counts()[0] == 1 && counts()[1] == 0 && decoder[0] == 0 && decoder[1] == 0, "what the dead process held is given back");
	ssu_drop(decoder, counts());
	CHECK(counts()[0] == 1, "once");
	ssu_drop(app, counts());
	CHECK(!in_use(), "the last one gone: free");
	for (uint32_t i = 0; i < 16; i++) {
		CHECK(state[i] == 0, "nothing else in the page moved");
	}

	CHECK(ssu_book(0, 0, 1) == 15 && ssu_book(0, 15, 0) == SSU_BOOK_RELEASE, "no sweetsurfbook=: the board's own");
	CHECK(ssu_book(1, 0, 1) == 0 && ssu_book(1, 3, 0) == 3, "given, it decides");
	CHECK(ssu_book(1, 1, 1) == SSU_BOOK_USE && ssu_book(1, 0xf2, 0) == SSU_BOOK_REMOVE, "each alone, unknown bits dropped");

	if (failures) {
		printf("sweetsurf_use_test: %d FAILED\n", failures);
		return 1;
	}
	printf("sweetsurf_use_test: OK\n");
	return 0;
}
