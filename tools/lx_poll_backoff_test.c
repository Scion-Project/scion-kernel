// SPDX-License-Identifier: MIT-0
/*
 * wifi/lx/brcmfmac/lx_poll_backoff.h: off by default (every wait is brcmfmac_poll_ms), the wait doubles only after
 * LX_BACKOFF_EMPTY empty looks, never passes the ceiling or LX_BACKOFF_MAX_MS, never drops under the base, and the first
 * look that finds something puts it back to the base at once. Built by tools/lx-poll-backoff-test.sh.
 */
#include <stdio.h>
#include <stdint.h>
#include "lx_poll_backoff.h"

static unsigned checks, failures;

#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; if (failures < 20) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

int
main(void)
{
	struct lx_backoff b;

	/* the ceiling as given */
	CHECK(lx_backoff_ceiling(2, 0) == 0, "0 is off");
	CHECK(lx_backoff_ceiling(2, 1) == 2, "under the base: the base");
	CHECK(lx_backoff_ceiling(2, 32) == 32, "as given");
	CHECK(lx_backoff_ceiling(2, 1000) == LX_BACKOFF_MAX_MS, "at most LX_BACKOFF_MAX_MS");

	/* off: the base, always, whatever is found (today's behaviour) */
	for (unsigned base = 1; base <= 20; base++) {
		b = (struct lx_backoff){ 0, 0 };
		for (unsigned i = 0; i < 10000; i++) {
			unsigned w = lx_backoff_next(&b, base, lx_backoff_ceiling(base, 0), (i % 997) == 0);
			CHECK(w == base, "off: base %u look %u waits %u", base, i, w);
		}
	}

	/* a quiet link: 2 ms, then 4 after 64 empty looks, 8, 16, 32, and there it stays */
	b = (struct lx_backoff){ 0, 0 };
	unsigned c = lx_backoff_ceiling(2, 32), w = 0, t = 0;
	for (unsigned i = 0; i < LX_BACKOFF_EMPTY - 1; i++) {
		w = lx_backoff_next(&b, 2, c, 0);
		CHECK(w == 2, "before %u empty looks: 2 ms (look %u: %u)", LX_BACKOFF_EMPTY, i, w);
	}
	w = lx_backoff_next(&b, 2, c, 0);
	CHECK(w == 4, "after %u empty looks: 4 ms (%u)", LX_BACKOFF_EMPTY, w);
	for (unsigned i = 0; i < 100000; i++) {
		unsigned n = lx_backoff_next(&b, 2, c, 0);
		CHECK(n == w || n == 2 * w || (n == c && w > c / 2), "only doubling, up to the ceiling (%u -> %u)", w, n);
		CHECK(n <= c && n >= 2, "within base and ceiling (%u)", n);
		w = n;
		t += n;
	}
	CHECK(w == 32, "a quiet link settles at the ceiling (%u)", w);
	CHECK(t >= 2u * 100000 && t <= 32u * 100000, "100000 looks wait between base and ceiling each (%u ms)", t);

	/* something found: the base at once, and the count of empty looks starts again */
	w = lx_backoff_next(&b, 2, c, 1);
	CHECK(w == 2, "found: the base at once (%u)", w);
	for (unsigned i = 0; i < LX_BACKOFF_EMPTY - 1; i++) {
		w = lx_backoff_next(&b, 2, c, 0);
		CHECK(w == 2, "after a find, %u empty looks again before it doubles (%u)", LX_BACKOFF_EMPTY, w);
	}

	/* a ceiling that is not a power of two times the base: reached, not passed */
	b = (struct lx_backoff){ 0, 0 };
	for (unsigned i = 0; i < 10000; i++) {
		w = lx_backoff_next(&b, 3, lx_backoff_ceiling(3, 50), 0);
		CHECK(w >= 3 && w <= 50, "base 3, ceiling 50: %u", w);
	}
	CHECK(w == 50, "base 3, ceiling 50: settles at 50 (%u)", w);

	/* a grid: any base, ceiling and pattern of finds keeps the wait in [base, ceiling]; a find always gives the base */
	for (unsigned base = 1; base <= 20; base++) {
		for (unsigned given = 0; given <= 60; given += 3) {
			unsigned ceil = lx_backoff_ceiling(base, given);
			for (unsigned every = 1; every <= 400; every = every * 3 + 1) {
				b = (struct lx_backoff){ 0, 0 };
				for (unsigned i = 0; i < 3000; i++) {
					int found = i % every == 0;
					unsigned n = lx_backoff_next(&b, base, ceil, found);
					unsigned top = ceil > base ? ceil : base;
					CHECK(n >= base && n <= top && n <= (LX_BACKOFF_MAX_MS > base ? LX_BACKOFF_MAX_MS : base),
					    "base %u given %u every %u look %u: %u", base, given, every, i, n);
					if (found) {
						CHECK(n == base, "base %u given %u: a find gives the base (%u)", base, given, n);
					}
				}
			}
		}
	}

	/* the looks a second on a quiet link: 500 today at 2 ms, about 31 at a 32 ms ceiling */
	CHECK(1000 / 32 < 500 / 10, "at least ten times fewer looks at the ceiling");
	printf("lx_poll_backoff_test: %u checks, %u failures\n", checks, failures);
	return (failures != 0);
}
