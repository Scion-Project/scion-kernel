// SPDX-License-Identifier: MIT-0
/*
 * drivers/gpu/mali/hakios.mali_pool.h: closed buffers of the Galaxy S9's Mali kept for the next buffer of the same size (the
 * iOS 27 fork's iokit/Kernel/arm/StarbiteMali.cpp). A buffer is write-combined kernel memory: to make one takes the VM's
 * pages, each page's cache attribute changed and every line of it cleaned, and to free one all of that back, 2 to 3.5 ms a
 * pair on the author's S9+ and 80 pairs a second while a home screen is swiped. What is decided here is only which buffer is
 * given, which are kept and which go: how much stays is bounded in pages and in number, the oldest go first. The caller
 * holds a lock around each call, zeroes what it takes, and frees what it is handed.
 *
 * Plain C, tested on the host (tools/mali-pool-test.sh). The idea and its figures are danstronics'
 * (https://github.com/danstronics/ios27-s9plus-exynos, 25 December 2026).
 */
#ifndef HAKIOS_MALI_POOL_H
#define HAKIOS_MALI_POOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MALI_POOL_BUFFERS       96u

/* zeroed but for `cap`: empty */
struct mali_pool {
	struct mali_pool_buffer {
		void *mem;
		uint32_t pages;
	} kept[MALI_POOL_BUFFERS];      /* the oldest first */
	uint32_t count;
	uint64_t pages;                 /* of all of them */
	uint64_t cap;                   /* pages at most (0: nothing is kept) */
};

static inline void *
mali_pool_remove(struct mali_pool *p, uint32_t at)
{
	void *mem = p->kept[at].mem;

	p->pages -= p->kept[at].pages;
	p->count--;
	for (uint32_t i = at; i < p->count; i++) {
		p->kept[i] = p->kept[i + 1];
	}
	return mem;
}

/* the oldest buffer that has to go before at most `pages` stay and one more has a place; NULL: none */
static inline void *
mali_pool_over(struct mali_pool *p, uint64_t pages)
{
	return p->count != 0 && (p->pages > pages || p->count == MALI_POOL_BUFFERS) ? mali_pool_remove(p, 0) : NULL;
}

/* is a buffer of this size kept at all: one that would take more than half the room would empty it for itself */
static inline bool
mali_pool_takes(const struct mali_pool *p, uint32_t pages)
{
	return pages != 0 && pages <= p->cap / 2;
}

/* true: the pool has the buffer now. false: it has no place (the caller frees it) */
static inline bool
mali_pool_put(struct mali_pool *p, void *mem, uint32_t pages)
{
	if (!mali_pool_takes(p, pages) || p->count == MALI_POOL_BUFFERS || p->pages + pages > p->cap) {
		return false;
	}
	p->kept[p->count].mem = mem;
	p->kept[p->count++].pages = pages;
	p->pages += pages;
	return true;
}

/* the buffer of exactly this size that was kept last, the caller's now; NULL: none */
static inline void *
mali_pool_take(struct mali_pool *p, uint32_t pages)
{
	for (uint32_t i = p->count; i > 0; i--) {
		if (p->kept[i - 1].pages == pages) {
			return mali_pool_remove(p, i - 1);
		}
	}
	return NULL;
}

#endif
