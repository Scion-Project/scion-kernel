// SPDX-License-Identifier: MIT-0
/*
 * drivers/core/hakios.lowmem.h on a computer: the scan over the RAM beside the page array (the S9's map as phone 2's
 * recovery kernel reports it), which requests only that RAM can serve, and the ceiling check after an allocation,
 * with the allocations phone 2 saw on 12 Dec 2026 (tools/lowmem-test.sh).
 */
#include <stdio.h>
#include <stdlib.h>
#include "../drivers/core/hakios.lowmem.h"

static unsigned long checks, failed;

#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("lowmem: FAILED line %d: %s\n", __LINE__, #c); } } while (0)

#define SHIFT 14u                       /* the kernel's 16 KB pages */
#define PN(a) ((uint64_t)(a) >> SHIFT)

/* the S9's lower bank as the kernel gets it: the seven ranges of tools/ios27/adt-extra-ram.py (/chosen hakios-extra-ram) */
#define RANGE(from, to) { PN(from), PN((to) - (from)) }
static const struct hakios_lowmem_range s9[] = {
	RANGE(0x80200000ull, 0x8F000000ull),
	RANGE(0x92000000ull, 0xAF800000ull),    /* to rkp_region */
	RANGE(0xB1800000ull, 0xB8000000ull),    /* to tima_region */
	RANGE(0xB8200000ull, 0xBC800000ull),
	RANGE(0xC0080000ull, 0xCC000000ull),    /* to the boot panel's buffer and the codec block's window */
	RANGE(0xD0000000ull, 0xD8000000ull),    /* to the display's carve-out */
	RANGE(0xE3700000ull, 0xF0000000ull),
};
#define S9_N (sizeof(s9) / sizeof(s9[0]))
#define ARRAY_FIRST PN(0x880000000ull)                  /* the window: the VM's page array */
#define RAM_TOP 0x8E0000000ull

struct memory {
	uint64_t first;         /* page number of offset 0 */
	uint64_t hole;          /* byte offset whose page is not there; UINT64_MAX none */
	uint64_t jump_at, jump_to;      /* from this offset on the pages are at jump_to; UINT64_MAX none */
};

static uint64_t
page_of(void *ctx, uint64_t at)
{
	const struct memory *m = ctx;

	if (at == m->hole) {
		return 0;
	}
	if (at >= m->jump_at) {
		return m->jump_to + ((at - m->jump_at) >> SHIFT);
	}
	return m->first + (at >> SHIFT);
}

int
main(void)
{
	uint64_t total = hakios_lowmem_pages(s9, S9_N);
	uint64_t seen = 0, last = 0, runs = 0;

	/* the scan: every page once, rising inside a range, a break exactly at each range's end */
	CHECK(total == PN(0x57C80000ull));                              /* 1404.5 MB; make-boot-image.sh prints 1404 */
	for (uint64_t i = 0; i < total; i++) {
		uint64_t p = hakios_lowmem_page(s9, S9_N, i);
		bool in = false;

		for (unsigned r = 0; r < S9_N; r++) {
			in = in || (p >= s9[r].first && p < s9[r].first + s9[r].pages);
		}
		CHECK(in);
		if (p != last + 1) {
			runs++;
		}
		last = p;
		seen++;
	}
	CHECK(seen == total && runs == S9_N);
	CHECK(hakios_lowmem_page(s9, S9_N, 0) == PN(0x80200000ull));
	CHECK(hakios_lowmem_page(s9, S9_N, PN(0x0EE00000ull) - 1) == PN(0x8EFFC000ull));
	CHECK(hakios_lowmem_page(s9, S9_N, PN(0x0EE00000ull)) == PN(0x92000000ull));
	CHECK(hakios_lowmem_page(s9, S9_N, total - 1) == PN(0xEFFFC000ull));
	CHECK(hakios_lowmem_page(s9, S9_N, total) == 0);
	CHECK(hakios_lowmem_page(s9, S9_N, UINT64_MAX) == 0);
	CHECK(hakios_lowmem_page(s9, 0, 0) == 0 && hakios_lowmem_pages(s9, 0) == 0);

	/* which requests the array cannot serve */
	CHECK(hakios_lowmem_only_beside(PN(0xFFFFFFFFull), ARRAY_FIRST));       /* a 32-bit mask */
	CHECK(hakios_lowmem_only_beside(PN(0x7FFFFFFFFull), ARRAY_FIRST));      /* 35 bits: still below the window */
	CHECK(hakios_lowmem_only_beside(ARRAY_FIRST - 1, ARRAY_FIRST));
	CHECK(!hakios_lowmem_only_beside(ARRAY_FIRST, ARRAY_FIRST));            /* the array's first page will do */
	CHECK(!hakios_lowmem_only_beside(PN(0xFFFFFFFFFull), ARRAY_FIRST));     /* 36 bits: all of it */
	CHECK(!hakios_lowmem_only_beside(0, ARRAY_FIRST));                      /* no ceiling named */

	/* one page against a ceiling: every byte of it, not its first */
	CHECK(hakios_lowmem_page_fits(PN(0xFFFFC000ull), SHIFT, 0xFFFFFFFFull));        /* the last page below 4 GB */
	CHECK(!hakios_lowmem_page_fits(PN(0x100000000ull), SHIFT, 0xFFFFFFFFull));
	CHECK(!hakios_lowmem_page_fits(PN(0xFFFFC000ull), SHIFT, 0xFFFFEFFFull));       /* the ceiling inside the page */
	CHECK(hakios_lowmem_page_fits(PN(0xFFFF8000ull), SHIFT, 0xFFFFBFFFull));
	CHECK(!hakios_lowmem_page_fits(PN(0x892a64000ull), SHIFT, 0xFFFFFFFFull));      /* phone 2: one page, mask ignored */
	CHECK(!hakios_lowmem_page_fits(0, SHIFT, 0xFFFFFFFFull));                       /* no page at all */
	CHECK(!hakios_lowmem_page_fits(UINT64_MAX, SHIFT, UINT64_MAX));                 /* no wrap */
	CHECK(!hakios_lowmem_page_fits((UINT64_MAX >> SHIFT) + 1, SHIFT, UINT64_MAX));
	CHECK(hakios_lowmem_page_fits(UINT64_MAX >> SHIFT, SHIFT, UINT64_MAX));
	CHECK(!hakios_lowmem_page_fits(1, SHIFT, 0x3FFF));                              /* a ceiling below the page */
	CHECK(hakios_lowmem_page_fits(1, SHIFT, 0x7FFF));

	/* which ceilings need the check */
	CHECK(hakios_lowmem_ceiling_binds(0xFFFFFFFFull, RAM_TOP));
	CHECK(hakios_lowmem_ceiling_binds(RAM_TOP - 2, RAM_TOP));
	CHECK(!hakios_lowmem_ceiling_binds(RAM_TOP - 1, RAM_TOP));
	CHECK(!hakios_lowmem_ceiling_binds(0xFFFFFFFFFull, RAM_TOP));
	CHECK(!hakios_lowmem_ceiling_binds(0, RAM_TOP));
	CHECK(!hakios_lowmem_ceiling_binds(0xFFFFFFFFull, 0));

	/* the check after an allocation */
	{
		struct memory low = { PN(0xC4000000ull), UINT64_MAX, UINT64_MAX, 0 };
		struct memory high = { PN(0x892a65000ull), UINT64_MAX, UINT64_MAX, 0 };  /* phone 2: not contiguous, mask ignored */
		struct memory edge = { PN(0xFFFF8000ull), UINT64_MAX, UINT64_MAX, 0 };   /* two pages fit, the third is at 4 GB */
		struct memory hole = { PN(0xC4000000ull), 5u << SHIFT, UINT64_MAX, 0 };
		struct memory mixed = { PN(0xC4000000ull), UINT64_MAX, 7u << SHIFT, PN(0x8844e4000ull) };

		CHECK(hakios_lowmem_first_above(page_of, &low, 45056, SHIFT, 0xFFFFFFFFull) == -1);
		CHECK(hakios_lowmem_first_above(page_of, &low, 192u << 20, SHIFT, 0xFFFFFFFFull) == -1);
		CHECK(hakios_lowmem_first_above(page_of, &high, 45056, SHIFT, 0xFFFFFFFFull) == 0);
		CHECK(hakios_lowmem_first_above(page_of, &edge, 2u << SHIFT, SHIFT, 0xFFFFFFFFull) == -1);
		CHECK(hakios_lowmem_first_above(page_of, &edge, 3u << SHIFT, SHIFT, 0xFFFFFFFFull) == (int64_t)(2u << SHIFT));
		CHECK(hakios_lowmem_first_above(page_of, &edge, (2u << SHIFT) + 1, SHIFT, 0xFFFFFFFFull) == (int64_t)(2u << SHIFT));
		CHECK(hakios_lowmem_first_above(page_of, &hole, 16u << SHIFT, SHIFT, 0xFFFFFFFFull) == (int64_t)(5u << SHIFT));
		CHECK(hakios_lowmem_first_above(page_of, &mixed, 16u << SHIFT, SHIFT, 0xFFFFFFFFull) == (int64_t)(7u << SHIFT));
		CHECK(hakios_lowmem_first_above(page_of, &mixed, 7u << SHIFT, SHIFT, 0xFFFFFFFFull) == -1);
		CHECK(hakios_lowmem_first_above(page_of, &low, 0, SHIFT, 0xFFFFFFFFull) == -1);
		/* a 31-bit mask on a phone whose RAM starts at 2 GB: nothing fits */
		CHECK(hakios_lowmem_first_above(page_of, &low, 1u << SHIFT, SHIFT, 0x7FFFFFFFull) == 0);
	}

	printf("lowmem: %lu checks, %lu failed\n", checks, failed);
	return failed != 0;
}
