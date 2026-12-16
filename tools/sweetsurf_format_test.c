/* SPDX-License-Identifier: MIT-0 */
/*
 * Host test of drivers/display/sweetsurf/hakios.sweetsurf_format.h, which IOSurface pixel formats the IOSurface stand-in
 * (the xnu fork's SweetSurface.cpp) refuses to make for sweetsurfcomp=N: every format whose top byte is '&' is refused
 * by default and with 1 and 2, the lossy spellings only with 2, nothing with 0; every other top byte (the plain formats
 * Core Animation, CoreVideo and the GPU bridge use, the small numeric ones, 0) is never refused; the boot-argument
 * parsing, the log throttle and the FourCC rendering.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../drivers/display/sweetsurf/hakios.sweetsurf_format.h"

static int failures;

#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)

#define FCC(a, b, c, d) (((uint32_t)(uint8_t)(a) << 24) | ((uint32_t)(uint8_t)(b) << 16) | ((uint32_t)(uint8_t)(c) << 8) | \
	(uint32_t)(uint8_t)(d))

/* plain formats the phones make surfaces of (CoreVideo / IOSurface names), and the numeric ones */
static const uint32_t plain[] = {
	FCC('B', 'G', 'R', 'A'), FCC('R', 'G', 'B', 'A'), FCC('R', 'G', 'h', 'A'), FCC('R', 'G', 'f', 'A'),
	FCC('4', '2', '0', 'v'), FCC('4', '2', '0', 'f'), FCC('x', '4', '2', '0'), FCC('2', 'v', 'u', 'y'),
	FCC('y', 'u', 'v', 's'), FCC('L', '0', '0', '8'), FCC('L', '0', '1', '6'), FCC('l', '1', '0', 'r'),
	FCC('w', '3', '0', 'r'), FCC('b', '3', 'a', '8'), FCC('A', 'B', 'G', 'R'), FCC('h', 's', 'd', '1'),
	FCC('f', 'd', 'e', 'p'), FCC('a', 'r', 'g', 'b'), 0, 0x20, 0x18, 0x10, 1,
};
/* the lossless-compressed spellings Core Animation and WebKit ask for */
static const uint32_t lossless[] = {
	FCC('&', 'B', 'G', 'A'), FCC('&', 'R', 'h', 'A'), FCC('&', 'b', '3', '8'), FCC('&', 'w', '3', 'r'),
	FCC('&', 'l', '1', 'r'), FCC('&', '8', 'v', '0'), FCC('&', '8', 'f', '0'), FCC('&', 0, 0, 0),
};

int
main(void)
{
	/* the boot argument */
	CHECK(ssf_mode(0, 0) == SSF_REFUSE_LOSSLESS, "no sweetsurfcomp=: the default refuses the lossless spellings");
	CHECK(ssf_mode(0, 2) == SSF_REFUSE_LOSSLESS, "not given: the value is ignored");
	CHECK(ssf_mode(1, 0) == SSF_ACCEPT_ALL, "sweetsurfcomp=0 accepts all");
	CHECK(ssf_mode(1, 1) == SSF_REFUSE_LOSSLESS, "sweetsurfcomp=1");
	CHECK(ssf_mode(1, 2) == SSF_REFUSE_COMPRESSED, "sweetsurfcomp=2");
	CHECK(ssf_mode(1, 3) == SSF_MODE_DEFAULT && ssf_mode(1, 0xffffffffu) == SSF_MODE_DEFAULT,
	    "an unknown value is the default");

	/* every 32-bit format's top byte, in every mode: refused exactly as documented */
	for (uint32_t mode = 0; mode <= 3; mode++) {
		for (uint32_t top = 0; top < 256; top++) {
			int lossy = strchr("-/|[]{}", (int)top) != NULL && top != 0;
			for (uint32_t low = 0; low < 0x1000000; low += 0x10101) {
				uint32_t f = top << 24 | low;
				int want = mode == 0 ? 0 : top == '&' ? 1 : mode == 2 ? lossy : 0;
				if (mode == 3) {
					/* ssf_refused takes a mode from ssf_mode; 3 never comes out of it, but must not refuse more
					 * than the default */
					want = top == '&';
				}
				int got = ssf_refused(mode, f);
				if (got != want) {
					CHECK(0, "mode %u format 0x%08x: refused %d, wanted %d", mode, f, got, want);
					goto next_mode;
				}
				CHECK(ssf_compressed(f) == (top == '&' || lossy), "format 0x%08x: compressed spelling", f);
			}
		}
next_mode:	;
	}

	/* the names */
	for (size_t i = 0; i < sizeof(plain) / sizeof(plain[0]); i++) {
		for (uint32_t mode = 0; mode <= 2; mode++) {
			CHECK(!ssf_refused(mode, plain[i]), "plain format 0x%08x refused in mode %u", plain[i], mode);
		}
		CHECK(!ssf_compressed(plain[i]), "plain format 0x%08x taken as compressed", plain[i]);
	}
	for (size_t i = 0; i < sizeof(lossless) / sizeof(lossless[0]); i++) {
		CHECK(!ssf_refused(SSF_ACCEPT_ALL, lossless[i]), "sweetsurfcomp=0 refuses 0x%08x", lossless[i]);
		CHECK(ssf_refused(ssf_mode(0, 0), lossless[i]), "the default accepts 0x%08x", lossless[i]);
		CHECK(ssf_refused(SSF_REFUSE_COMPRESSED, lossless[i]), "sweetsurfcomp=2 accepts 0x%08x", lossless[i]);
	}
	CHECK(!ssf_refused(ssf_mode(0, 0), FCC('-', 'B', 'G', 'A')), "the default leaves a lossy spelling alone");
	CHECK(ssf_refused(SSF_REFUSE_COMPRESSED, FCC('-', 'B', 'G', 'A')), "sweetsurfcomp=2 refuses a lossy spelling");

	/* the log throttle: the first 32 one by one, then the powers of two */
	uint32_t logged = 0;
	for (uint32_t n = 0; n <= 5000; n++) {
		logged += (uint32_t)ssf_log_refusal(n);
	}
	CHECK(!ssf_log_refusal(0), "refusal 0 does not exist");
	CHECK(ssf_log_refusal(1) && ssf_log_refusal(32) && !ssf_log_refusal(33) && ssf_log_refusal(64) &&
	    !ssf_log_refusal(65) && ssf_log_refusal(4096), "throttle points");
	CHECK(logged == 32 + 7, "1..5000: %u lines, wanted 39 (1-32, 64, 128, ..., 4096)", logged);
	CHECK(ssf_log_refusal(0x80000000u) && !ssf_log_refusal(0xffffffffu), "the throttle at the top of the counter");

	/* the FourCC rendering */
	char cc[5];
	memset(cc, 'x', sizeof(cc));
	ssf_fourcc(FCC('&', 'R', 'h', 'A'), cc);
	CHECK(strcmp(cc, "&RhA") == 0, "'&RhA' rendered as '%s'", cc);
	ssf_fourcc(0x20, cc);
	CHECK(strcmp(cc, "??? ") == 0, "0x20 rendered as '%s'", cc);
	ssf_fourcc(FCC(0x7f, 0x80, 0xff, 0x1f), cc);
	CHECK(strcmp(cc, "????") == 0, "unprintable bytes rendered as '%s'", cc);

	/* sweetsurfdim=N: the largest side create accepts */
	CHECK(ssf_create_dim(0, 0) == 16384 && ssf_create_dim(0, 1u << 20) == 16384, "absent: 16384 whatever the value");
	CHECK(ssf_create_dim(1, 0) == 16384 && ssf_create_dim(1, 1) == 16384 && ssf_create_dim(1, 16383) == 16384,
	    "a value under 16384 is the default (the cap is never lowered)");
	CHECK(ssf_create_dim(1, 16384) == 16384 && ssf_create_dim(1, 16385) == 16385 && ssf_create_dim(1, 65536) == 65536 &&
	    ssf_create_dim(1, 1u << 24) == (1u << 24), "16384 .. 2^24 are taken as given");
	CHECK(ssf_create_dim(1, (1u << 24) + 1) == 16384 && ssf_create_dim(1, 0xffffffffu) == 16384,
	    "a value over 2^24 is the default");
	for (uint32_t v = 0; v < (1u << 25); v += 4093) {
		uint32_t d = ssf_create_dim(1, v);
		CHECK(d >= SSF_DIM_DEFAULT && d <= SSF_DIM_MOST && (d == v || d == SSF_DIM_DEFAULT), "value %u gave %u", v, d);
	}
	/* a row of the widest surface (64 bytes an element, rounded up to 64) fits 32 bits */
	CHECK((uint64_t)SSF_DIM_MOST * 64 + 63 <= 0xffffffffull, "the widest row does not fit 32 bits");

	/* the sides: News' buffer (18432 x 1, 'L008') is refused by default and made with a larger side */
	CHECK(!ssf_dims_ok(18432, 1, ssf_create_dim(0, 0)), "18432 x 1 by default");
	CHECK(ssf_dims_ok(18432, 1, ssf_create_dim(1, 1u << 24)) && ssf_dims_ok(1, 18432, ssf_create_dim(1, 1u << 24)),
	    "18432 x 1 and 1 x 18432 with sweetsurfdim=16777216");
	CHECK(ssf_dims_ok(16384, 16384, 16384) && !ssf_dims_ok(16385, 1, 16384) && !ssf_dims_ok(1, 16385, 16384) &&
	    ssf_dims_ok(0, 0, 16384), "the edge of the default");
	CHECK(!ssf_dims_ok((1u << 24) + 1, 1, 1u << 24) && !ssf_dims_ok(1, 0xffffffffu, 1u << 24), "the edge of the most");

	/* the bytes of a plane's rows: in 64 bits, refused over the limit, never wrapped */
	uint32_t span = 0xdeadbeef;
	CHECK(ssf_span(18432, 1, 256u << 20, &span) && span == 18432, "18432 x 1: %u", span);
	CHECK(ssf_span(0, 5, 256u << 20, &span) && span == 0, "no bytes a row: %u", span);
	CHECK(ssf_span(1u << 14, 1u << 14, 256u << 20, &span) && span == (256u << 20), "exactly the limit: %u", span);
	span = 0xdeadbeef;
	CHECK(!ssf_span((1u << 14) + 1, 1u << 14, 256u << 20, &span) && span == 0xdeadbeef, "one byte a row over the limit");
	/* 2^20 x 2^14 = 2^34: wraps to 0 in 32 bits */
	CHECK(!ssf_span(1u << 20, 1u << 14, 256u << 20, &span) && span == 0xdeadbeef, "a product that wraps 32 bits to 0");
	CHECK(!ssf_span(0x10001, 0x10000, 256u << 20, &span), "a product that wraps 32 bits to 65536");
	CHECK(!ssf_span(0xffffffffu, 0xffffffffu, ~0ull, &span) && span == 0xdeadbeef,
	    "a result over 32 bits is refused whatever the limit");
	CHECK(ssf_span(0xffffffffu, 1, ~0ull, &span) && span == 0xffffffffu, "the largest 32-bit result");
	for (uint32_t r = 0; r < 70000; r += 37) {
		for (uint32_t b = 0; b < 70000; b += 911) {
			uint32_t got = 0xdeadbeef;
			uint64_t want = (uint64_t)b * r;
			int ok = ssf_span(b, r, 256u << 20, &got);
			CHECK(ok == (want <= (256u << 20)) && (ok ? got == want : got == 0xdeadbeef), "%u rows of %u", r, b);
		}
	}

	if (failures) {
		printf("sweetsurf_format_test: %d FAILED\n", failures);
		return 1;
	}
	printf("sweetsurf_format_test: all passed\n");
	return 0;
}
