/*
 * SPDX-License-Identifier: MIT-0
 *
 * drivers/gpu/mali/hakios.mali_pool.h: a buffer put in comes out once, to one caller, at its own size; the pool never holds
 * more than its cap; the oldest go first. A million random steps beside a plain list of what ought to be there.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hakios.mali_pool.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "mali_pool_test: line %d, step %ld: %s\n", __LINE__, step, #c); exit(1); } } while (0)

static long step;
static struct { char *mem; uint32_t pages; } list[4096];
static uint32_t listed;

static uint64_t
sum(void)
{
	uint64_t n = 0;

	for (uint32_t i = 0; i < listed; i++) {
		n += list[i].pages;
	}
	return n;
}

static void
drop(uint32_t at)
{
	memmove(&list[at], &list[at + 1], (--listed - at) * sizeof(list[0]));
}

/* as the driver closes a buffer: the oldest go until it has room */
static void
close_buffer(struct mali_pool *p, char *mem, uint32_t pages)
{
	if (mali_pool_takes(p, pages)) {
		void *old;

		while ((old = mali_pool_over(p, p->cap - pages)) != NULL) {
			CHECK(listed != 0 && old == list[0].mem);
			free(old);
			drop(0);
		}
		CHECK(mali_pool_put(p, mem, pages));
		list[listed].mem = mem;
		list[listed++].pages = pages;
	} else {
		CHECK(pages > p->cap / 2);
		CHECK(!mali_pool_put(p, mem, pages));
		free(mem);
	}
}

static void
walk(uint64_t cap, uint32_t sizes)
{
	struct mali_pool pool = { .cap = cap };

	for (long k = 0; k < 250000; k++, step++) {
		const uint32_t pages = 4u * (1 + (uint32_t)rand() % sizes);

		if (rand() % 1000 == 0) {                       /* all of it back, as the driver does after a rest */
			void *old;

			while ((old = mali_pool_over(&pool, 0)) != NULL) {
				CHECK(old == list[0].mem);
				free(old);
				drop(0);
			}
			CHECK(listed == 0 && pool.pages == 0);
		} else if (rand() % 100 < 45) {
			char *got = mali_pool_take(&pool, pages);
			uint32_t at = listed;

			while (at > 0 && list[at - 1].pages != pages) {
				at--;
			}
			CHECK(got == (at != 0 ? list[at - 1].mem : NULL));
			if (got != NULL) {
				free(got);
				drop(at - 1);
			}
		} else {
			close_buffer(&pool, malloc(1), pages);
		}
		CHECK(pool.count == listed && pool.pages == sum());
		CHECK(pool.pages <= cap && pool.count <= MALI_POOL_BUFFERS);
	}
	while (listed != 0) {
		free(mali_pool_over(&pool, 0));
		drop(0);
	}
}

int
main(void)
{
	struct mali_pool pool = { .cap = 100 };
	char a, b;

	srand(9810);
	CHECK(mali_pool_take(&pool, 4) == NULL && mali_pool_over(&pool, 0) == NULL);
	CHECK(!mali_pool_put(&pool, &a, 0) && !mali_pool_put(&pool, &a, 51) && mali_pool_put(&pool, &a, 50));
	CHECK(mali_pool_put(&pool, &b, 50) && !mali_pool_put(&pool, &b, 4));    /* full to the page */
	CHECK(mali_pool_take(&pool, 49) == NULL && mali_pool_take(&pool, 50) == &b && mali_pool_take(&pool, 50) == &a);
	pool.cap = 0;
	CHECK(!mali_pool_takes(&pool, 4) && !mali_pool_put(&pool, &a, 4));
	pool.cap = 16384;
	for (uint32_t i = 0; i < MALI_POOL_BUFFERS; i++) {
		CHECK(mali_pool_put(&pool, &a, 4));
	}
	CHECK(!mali_pool_put(&pool, &a, 4) && pool.count == 96);        /* no place, though there is room */
	walk(16384, 512);               /* the cap decides */
	walk(16384, 8);                 /* the number of buffers decides */
	walk(64, 12);
	walk(0, 4);
	printf("mali_pool_test: a million steps: each buffer out once, at its size, the oldest first, never over the cap\n");
	return 0;
}
