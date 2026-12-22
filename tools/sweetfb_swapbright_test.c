/* SPDX-License-Identifier: MIT-0 */
/* hakios.sweetfb_swapbright.h on a host: cc -Wall -Werror -Idrivers/display/sweetfb tools/sweetfb_swapbright_test.c -lm */
#include <math.h>
#include <stdio.h>
#include "hakios.sweetfb_swapbright.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static uint64_t
raw(double d)
{
	uint64_t b;

	memcpy(&b, &d, sizeof(b));
	return b;
}

int
main(void)
{
	uint8_t rec[0x400] = { 0 };
	uint64_t bits = 7;
	uint32_t nits = 0;
	int level = 0;
	double half = 0.5;

	CHECK(!sfsb_read(rec, sizeof(rec), &bits) && bits == 7);        /* no brightness set */
	rec[SFSB_SET] = 1;
	memcpy(rec + SFSB_VALUE, &half, sizeof(half));
	CHECK(!sfsb_read(rec, SFSB_VALUE + 7, &bits) && bits == 7);     /* too short by a byte */
	CHECK(sfsb_read(rec, SFSB_VALUE + 8, &bits) && bits == raw(0.5));
	CHECK(sfsb_decode(bits, &level, &nits) == 0 && level == 127);
	CHECK(sfsb_decode(raw(1.0), &level, &nits) == 0 && level == 255);
	CHECK(sfsb_decode(raw(0.0), &level, &nits) == 0 && level == SFSB_FLOOR);
	CHECK(sfsb_decode(raw(-1.0), &level, &nits) == 0 && level == SFSB_FLOOR);
	CHECK(sfsb_decode(raw(NAN), &level, &nits) == 0 && level == SFSB_FLOOR);
	CHECK(sfsb_decode(raw(INFINITY), &level, &nits) == 0 && level == SFSB_FLOOR);
	CHECK(sfsb_decode(raw(1e-300), &level, &nits) == 0 && level == SFSB_FLOOR);
	CHECK(sfsb_decode(raw(2.0), &level, &nits) == 1 && nits == SFSB_NITS_MIN);
	CHECK(sfsb_decode(raw(1400.0), &level, &nits) == 1 && nits == 1400);
	for (double d = 0.001; d < 5000; d *= 1.0137) {                /* against the host's own floating point */
		uint64_t want = (uint64_t)floor(d * 1000), got = sfsb_milli(raw(d));

		CHECK(got == want || got + 1 == want || got == want + 1);
	}
	printf("sweetfb_swapbright_test: %s\n", fails ? "FAILED" : "all passed");
	return fails != 0;
}
