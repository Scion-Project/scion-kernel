/* SPDX-License-Identifier: MIT */
/* The buffers of finished passes, kept for the next ones (N11). */
#include <stdlib.h>
#include <string.h>

#include "mm_log.h"
#include "support/bo_cache.h"

#define MM_BO_CACHE_LIMIT (32ull << 20) /* bytes kept: a frame's passes on the phone use well under 4 MiB */

void
mm_bo_cache_init(struct mm_bo_cache *c, struct mm_gpu *gpu)
{
   memset(c, 0, sizeof(*c));
   pthread_mutex_init(&c->lock, NULL);
   c->gpu = gpu;
   c->limit = MM_BO_CACHE_LIMIT;
}

unsigned mm_cache_mutation; /* 1: the ownership checks off (the twin of P3's); 2: passes leak their buffers (the leak test's) */

static unsigned
mm_owned_slot(const struct mm_bo_cache *c, uint64_t gpu)
{
   uint64_t h = gpu * 0x9e3779b97f4a7c15ull;
   return (unsigned)(h >> 32) & (c->owned_cap - 1);
}

/* c->lock held. False: a live pass owns it already. */
static bool
mm_owned_add(struct mm_bo_cache *c, uint64_t gpu)
{
   if (!gpu)
      return true;
   if (2 * (c->owned_n + 1) > c->owned_cap) {
      const unsigned cap = c->owned_cap ? 2 * c->owned_cap : 256;
      uint64_t *t = calloc(cap, sizeof(*t));
      if (!t)
         return true; /* not followed: no refusal */
      uint64_t *old = c->owned;
      const unsigned old_cap = c->owned_cap;
      c->owned = t;
      c->owned_cap = cap;
      for (unsigned i = 0; i < old_cap; i++) {
         if (!old[i])
            continue;
         unsigned j = mm_owned_slot(c, old[i]);
         while (t[j])
            j = (j + 1) & (cap - 1);
         t[j] = old[i];
      }
      free(old);
   }
   unsigned i = mm_owned_slot(c, gpu);
   while (c->owned[i]) {
      if (c->owned[i] == gpu)
         return false;
      i = (i + 1) & (c->owned_cap - 1);
   }
   c->owned[i] = gpu;
   c->owned_n++;
   return true;
}

/* c->lock held: backward-shift deletion */
static void
mm_owned_remove(struct mm_bo_cache *c, uint64_t gpu)
{
   if (!gpu || !c->owned_cap)
      return;
   const unsigned mask = c->owned_cap - 1;
   unsigned i = mm_owned_slot(c, gpu);
   while (c->owned[i] && c->owned[i] != gpu)
      i = (i + 1) & mask;
   if (!c->owned[i])
      return;
   c->owned[i] = 0;
   c->owned_n--;
   for (unsigned j = (i + 1) & mask; c->owned[j]; j = (j + 1) & mask) {
      const unsigned want = mm_owned_slot(c, c->owned[j]);
      /* move j back to i when its home is not in (i, j] cyclically */
      if ((j > i && (want <= i || want > j)) || (j < i && (want <= i && want > j))) {
         c->owned[i] = c->owned[j];
         c->owned[j] = 0;
         i = j;
      }
   }
}

void
mm_bo_cache_finish(struct mm_bo_cache *c)
{
   for (unsigned i = 0; i < c->n; i++)
      c->gpu->ops->bo_free(c->gpu->impl, &c->bos[i]);
   free(c->bos);
   c->bos = NULL;
   c->n = c->cap = 0;
   c->bytes = 0;
   free(c->owned);
   c->owned = NULL;
   c->owned_n = c->owned_cap = 0;
   pthread_mutex_destroy(&c->lock);
}

/* A cached buffer of at least `size` bytes and at most twice that (the smallest such), or false. */
bool
mm_bo_cache_take(struct mm_bo_cache *c, uint64_t size, bool exec, struct mm_bo *out)
{
   pthread_mutex_lock(&c->lock);
   int best = -1;
   for (unsigned i = 0; i < c->n; i++) {
      const struct mm_bo *b = &c->bos[i];
      if (b->size >= size && b->size <= 2 * size && b->exec == exec && (best < 0 || b->size < c->bos[best].size))
         best = i;
   }
   while (best >= 0) {
      *out = c->bos[best];
      c->bytes -= out->size;
      memmove(&c->bos[best], &c->bos[best + 1], (c->n - best - 1) * sizeof(*c->bos));
      c->n--;
      if (mm_cache_mutation || mm_owned_add(c, out->gpu)) {
         c->reuses++;
         break;
      }
      /* a live pass owns it: not ours to hand out (nor to free); dropped, and the search goes on */
      c->double_owned++;
      mm_log(MM_DRIVER ": pass cache: buffer 0x%llx (%llu bytes) is a live pass's already: not handed out again "
             "(%llu times)", (unsigned long long)out->gpu, (unsigned long long)out->size,
             (unsigned long long)c->double_owned);
      best = -1;
      for (unsigned i = 0; i < c->n; i++) {
         const struct mm_bo *b = &c->bos[i];
         if (b->size >= size && b->size <= 2 * size && b->exec == exec && (best < 0 || b->size < c->bos[best].size))
            best = i;
      }
   }
   pthread_mutex_unlock(&c->lock);
   return best >= 0;
}

/* A new buffer a pass owns (c->lock taken here). */
void
mm_bo_cache_own_new(struct mm_bo_cache *c, const struct mm_bo *bo)
{
   pthread_mutex_lock(&c->lock);
   if (!mm_owned_add(c, bo->gpu) && !mm_cache_mutation) {
      c->double_owned++;
      mm_log(MM_DRIVER ": pass cache: a new buffer at 0x%llx is a live pass's already (%llu times)",
             (unsigned long long)bo->gpu, (unsigned long long)c->double_owned);
   }
   pthread_mutex_unlock(&c->lock);
}

/* A pass's buffer goes: no longer owned (c->lock taken here). */
void
mm_bo_cache_disown(struct mm_bo_cache *c, uint64_t gpu)
{
   pthread_mutex_lock(&c->lock);
   mm_owned_remove(c, gpu);
   pthread_mutex_unlock(&c->lock);
}

/* Keeps BO for a later pass; past the limit, the oldest go back to the kernel. */
void
mm_bo_cache_put(struct mm_bo_cache *c, struct mm_bo *bo)
{
   pthread_mutex_lock(&c->lock);
   bool kept = false;
   if (!mm_cache_mutation) {
      bool twice = false;
      for (unsigned i = 0; i < c->n && !twice; i++)
         twice = c->bos[i].gpu == bo->gpu;
      if (twice) { /* in the cache already: a second put would hand it to two passes */
         c->double_put++;
         pthread_mutex_unlock(&c->lock);
         mm_log(MM_DRIVER ": pass cache: buffer 0x%llx put back twice: the second refused (%llu times)",
                (unsigned long long)bo->gpu, (unsigned long long)c->double_put);
         memset(bo, 0, sizeof(*bo));
         return;
      }
   }
   if (bo->size <= c->limit) {
      if (c->n == c->cap) {
         const unsigned cap = c->cap ? 2 * c->cap : 32;
         struct mm_bo *bos = realloc(c->bos, cap * sizeof(*bos));
         if (bos) {
            c->bos = bos;
            c->cap = cap;
         }
      }
      if (c->n < c->cap) {
         c->bos[c->n++] = *bo;
         c->bytes += bo->size;
         kept = true;
      }
   }
   unsigned drop = 0;
   while (drop < c->n && c->bytes > c->limit)
      c->bytes -= c->bos[drop++].size;
   struct mm_bo trimmed[64];
   unsigned nt = 0;
   for (unsigned i = 0; i < drop; i++) {
      if (nt == sizeof(trimmed) / sizeof(trimmed[0])) {
         c->gpu->ops->bo_free(c->gpu->impl, &c->bos[i]); /* rare: freed under the lock */
         continue;
      }
      trimmed[nt++] = c->bos[i];
   }
   memmove(c->bos, c->bos + drop, (c->n - drop) * sizeof(*c->bos));
   c->n -= drop;
   c->trims += drop;
   pthread_mutex_unlock(&c->lock);
   for (unsigned i = 0; i < nt; i++)
      c->gpu->ops->bo_free(c->gpu->impl, &trimmed[i]);
   if (!kept)
      c->gpu->ops->bo_free(c->gpu->impl, bo);
}

void
mm_device_bo_cache_refusals(struct mm_device *dev, uint64_t *double_owned, uint64_t *double_put)
{
   struct mm_bo_cache *c = mm_device_bo_cache(dev);
   pthread_mutex_lock(&c->lock);
   if (double_owned)
      *double_owned = c->double_owned;
   if (double_put)
      *double_put = c->double_put;
   pthread_mutex_unlock(&c->lock);
}

/* P8: gives back the oldest buffers until at most `keep` bytes stay (0: all) */
uint64_t
mm_device_bo_cache_trim_to(struct mm_device *dev, uint64_t keep, unsigned *count)
{
   struct mm_bo_cache *c = mm_device_bo_cache(dev);
   pthread_mutex_lock(&c->lock);
   unsigned n = 0;
   uint64_t bytes = 0;
   while (n < c->n && c->bytes - bytes > keep)
      bytes += c->bos[n++].size;
   struct mm_bo *gone = n ? malloc(n * sizeof(*gone)) : NULL;
   if (n && !gone) {
      pthread_mutex_unlock(&c->lock);
      if (count)
         *count = 0;
      return 0;
   }
   if (n) {
      memcpy(gone, c->bos, n * sizeof(*gone));
      memmove(c->bos, c->bos + n, (c->n - n) * sizeof(*c->bos));
   }
   c->n -= n;
   c->bytes -= bytes;
   c->trims += n;
   if (!c->n) {
      free(c->bos);
      c->bos = NULL;
      c->cap = 0;
   }
   pthread_mutex_unlock(&c->lock);
   for (unsigned i = 0; i < n; i++)
      c->gpu->ops->bo_free(c->gpu->impl, &gone[i]);
   free(gone);
   if (count)
      *count = n;
   return bytes;
}

uint64_t
mm_device_bo_cache_trim(struct mm_device *dev, unsigned *count)
{
   return mm_device_bo_cache_trim_to(dev, 0, count);
}

void
mm_device_bo_cache_put_test(struct mm_device *dev, struct mm_bo *bo)
{
   mm_bo_cache_put(mm_device_bo_cache(dev), bo);
}

bool
mm_device_bo_cache_take_test(struct mm_device *dev, uint64_t size, struct mm_bo *out)
{
   return mm_bo_cache_take(mm_device_bo_cache(dev), size, false, out);
}

void
mm_device_bo_cache_disown_test(struct mm_device *dev, uint64_t gpu)
{
   mm_bo_cache_disown(mm_device_bo_cache(dev), gpu);
}

void
mm_device_bo_cache_stats(struct mm_device *dev, struct mm_bo_cache_stats *out)
{
   struct mm_bo_cache *c = mm_device_bo_cache(dev);
   pthread_mutex_lock(&c->lock);
   *out = (struct mm_bo_cache_stats){c->creates, c->reuses, c->trims, c->bytes, c->n};
   pthread_mutex_unlock(&c->lock);
}

void
mm_device_bo_cache_limit(struct mm_device *dev, uint64_t limit)
{
   struct mm_bo_cache *c = mm_device_bo_cache(dev);
   pthread_mutex_lock(&c->lock);
   c->limit = limit;
   /* what is over the new limit goes back now */
   while (c->n && c->bytes > c->limit) {
      struct mm_bo b = c->bos[0];
      memmove(c->bos, c->bos + 1, (c->n - 1) * sizeof(*c->bos));
      c->n--;
      c->bytes -= b.size;
      c->trims++;
      c->gpu->ops->bo_free(c->gpu->impl, &b);
   }
   pthread_mutex_unlock(&c->lock);
}
