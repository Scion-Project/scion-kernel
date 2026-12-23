/* SPDX-License-Identifier: MIT */
#ifndef NM_BO_CACHE_H
#define NM_BO_CACHE_H

#include <pthread.h>

#include "mm_device.h"

/* N11: the buffers of finished passes, kept for the next ones, so a steady frame makes no kernel buffer (N10.2 on the
 * phone: 1807 creates of 366 us each per 10 s, every pass creating and closing its 64 KiB descriptor buffers). A
 * buffer comes back only from a command buffer that completed cleanly (a faulted or timed-out job may still write
 * it); the cache keeps at most `limit` bytes, the oldest given back to the kernel first. */
struct mm_bo_cache {
   pthread_mutex_t lock;
   struct mm_gpu *gpu;
   struct mm_bo *bos; /* oldest first */
   unsigned n, cap;
   uint64_t bytes, limit;
   uint64_t creates, reuses, trims; /* kernel buffers made for passes, taken from the cache, given back over the limit */
   /* P3: the buffers live passes own, by GPU address (open addressing, 0 empty): a buffer handed to a second pass, or
    * put in the cache twice, is refused and counted instead (the 22-minute fault of N12.1 looked like two passes
    * writing one buffer) */
   uint64_t *owned;
   unsigned owned_cap, owned_n;
   uint64_t double_owned, double_put;
};

/* A device's, which its back end keeps */
struct mm_bo_cache *mm_device_bo_cache(struct mm_device *);

void mm_bo_cache_init(struct mm_bo_cache *, struct mm_gpu *);
void mm_bo_cache_finish(struct mm_bo_cache *);
/* A kept buffer of at least `size`, the caller's from here on; false: there is none, make one and say so
 * (mm_bo_cache_own_new) */
bool mm_bo_cache_take(struct mm_bo_cache *, uint64_t size, bool exec, struct mm_bo *out);
void mm_bo_cache_own_new(struct mm_bo_cache *, const struct mm_bo *);
/* A pass is done with a buffer: kept, or only no longer the pass's (its owner frees it) */
void mm_bo_cache_put(struct mm_bo_cache *, struct mm_bo *);
void mm_bo_cache_disown(struct mm_bo_cache *, uint64_t gpu);

#endif /* NM_BO_CACHE_H */
