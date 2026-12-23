/* SPDX-License-Identifier: MIT */
/* Released memory kept to be used again, newest first and up to a limit, and how much of it is given back. */
#include "device/device.h"

static uint64_t
mo_bo_class_size(uint64_t min_bytes)
{
   const uint64_t aligned = min_bytes ? ((min_bytes + 4095ull) & ~4095ull) : 4096ull;
   if (aligned <= 16384ull)
      return aligned;
   const uint64_t pages = aligned >> 12;
   const unsigned msb = 63u - (unsigned)__builtin_clzll(pages);
   const uint64_t gran = 1ull << (msb >= 2 ? msb - 2 : 0);
   return ((pages + gran - 1) & ~(gran - 1)) << 12;
}

bool
mo_bo_take(NmbDevice *d, uint64_t min_bytes, bool need_zero, const char *name, struct mm_bo *out, bool *recycled)
{
   if (recycled)
      *recycled = false;
   struct mo_res_cache *c = &d->res_cache;
   const uint64_t aligned = min_bytes ? ((min_bytes + 4095ull) & ~4095ull) : 4096ull;
   const uint64_t cls = mo_bo_class_size(aligned);

   pthread_mutex_lock(&c->lock);
   const bool enabled = c->limit > 0 && cls <= c->limit;
   int best = -1;
   if (enabled) {
      for (unsigned i = c->count; i > 0; i--) {
         const struct mm_bo *b = &c->bos[i - 1];
         if (b->size >= aligned && b->size <= cls && (best < 0 || b->size < c->bos[best].size)) {
            best = (int)(i - 1);
            if (b->size == cls)
               break;
         }
      }
      if (best >= 0) {
         *out = c->bos[best];
         c->bytes -= out->size;
         memmove(&c->bos[best], &c->bos[best + 1], (c->count - (unsigned)best - 1) * sizeof(*c->bos));
         c->count--;
         c->reuses++;
      }
   }
   pthread_mutex_unlock(&c->lock);

   if (best >= 0) {
      if (need_zero && out->cpu)
         memset(out->cpu, 0, min_bytes <= out->size ? min_bytes : out->size);
      if (recycled)
         *recycled = !need_zero;
      return true;
   }
   const uint64_t alloc_size = enabled ? cls : aligned;
   const double t0 = mo_now();
   const bool made = d->gpu->ops->bo_new(d->gpu->impl, alloc_size, false, name, out);
   mo_tls_costs.create += (mo_now() - t0) * 1e3;
   mo_tls_costs.creates++;
   if (!made)
      return false;
   pthread_mutex_lock(&c->lock);
   c->creates++;
   pthread_mutex_unlock(&c->lock);
   return true;
}

void
mo_bo_put(NmbDevice *d, struct mm_bo *bo)
{
   if (!d || !bo->size)
      return;
   if (bo->imported) {
      d->gpu->ops->bo_free(d->gpu->impl, bo);
      return;
   }
   struct mo_res_cache *c = &d->res_cache;
   pthread_mutex_lock(&c->lock);
   bool kept = false;
   if (c->limit && bo->size <= c->limit) {
      if (c->count == c->cap) {
         const unsigned cap = c->cap ? c->cap * 2 : 32;
         struct mm_bo *bos = realloc(c->bos, cap * sizeof(*bos));
         if (bos) {
            c->bos = bos;
            c->cap = cap;
         }
      }
      if (c->count < c->cap) {
         c->bos[c->count++] = *bo;
         c->bytes += bo->size;
         kept = true;
      }
   }
   struct mm_bo trimmed[64];
   unsigned nt = 0;
   while (c->count && c->bytes > c->limit) {
      struct mm_bo old = c->bos[0];
      c->bytes -= old.size;
      memmove(&c->bos[0], &c->bos[1], (c->count - 1) * sizeof(*c->bos));
      c->count--;
      c->trims++;
      if (nt < sizeof(trimmed) / sizeof(trimmed[0]))
         trimmed[nt++] = old;
      else
         d->gpu->ops->bo_free(d->gpu->impl, &old);
   }
   pthread_mutex_unlock(&c->lock);
   for (unsigned i = 0; i < nt; i++)
      d->gpu->ops->bo_free(d->gpu->impl, &trimmed[i]);
   if (!kept)
      d->gpu->ops->bo_free(d->gpu->impl, bo);
}

/* P8: the oldest go back until at most `keep` bytes stay (0: all) */
static uint64_t
mo_res_cache_trim_to(NmbDevice *d, uint64_t keep, unsigned *count)
{
   struct mo_res_cache *c = &d->res_cache;
   pthread_mutex_lock(&c->lock);
   unsigned n = 0;
   uint64_t bytes = 0;
   while (n < c->count && c->bytes - bytes > keep)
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
      memmove(c->bos, c->bos + n, (c->count - n) * sizeof(*c->bos));
   }
   c->count -= n;
   c->bytes -= bytes;
   c->trims += n;
   if (!c->count) {
      free(c->bos);
      c->bos = NULL;
      c->cap = 0;
   }
   pthread_mutex_unlock(&c->lock);
   for (unsigned i = 0; i < n; i++)
      d->gpu->ops->bo_free(d->gpu->impl, &gone[i]);
   free(gone);
   if (count)
      *count = n;
   return bytes;
}

unsigned mm_idle_keep_mutation;

/* P3/P8: gives back both caches down to a floor each (0, 0: all) */
uint64_t
mo_trim_keep(NmbDevice *d, const char *why, uint64_t keep_pass, uint64_t keep_res)
{
   unsigned np = 0, nr = 0;
   const uint64_t bp = mm_device_bo_cache_trim_to(d->dev, keep_pass, &np);
   const uint64_t br = mo_res_cache_trim_to(d, keep_res, &nr);
   pthread_mutex_lock(&d->trim_lock);
   d->trimmed_bytes += bp + br;
   pthread_mutex_unlock(&d->trim_lock);
   if (np + nr) {
      struct mm_bo_cache_stats pc = {0}, rc = {0};
      mm_device_bo_cache_stats(d->dev, &pc);
      mm_objects_res_cache_stats(d, &rc);
      mm_log("mali-metal: trim (%s): pass cache %u buffers (%.1f MiB), resource cache %u (%.1f MiB) given back; kept "
             "%u (%.1f MiB) and %u (%.1f MiB)",
             why, np, (double)bp / 1048576.0, nr, (double)br / 1048576.0, pc.count, (double)pc.bytes / 1048576.0,
             rc.count, (double)rc.bytes / 1048576.0);
   }
   return bp + br;
}

/* MM_IDLE_HEAP=1: the tiler heap too, now when no render pass is alive, else at the end of the last one */
uint64_t
mo_heap_give_back(NmbDevice *d, const char *why)
{
   pthread_mutex_lock(&d->trim_lock);
   const bool on = d->idle_heap;
   pthread_mutex_unlock(&d->trim_lock);
   if (!on)
      return 0;
   const uint64_t bytes = mm_device_heap_release(d->dev);
   if (bytes) {
      pthread_mutex_lock(&d->trim_lock);
      d->trimmed_bytes += bytes;
      d->heap_given_bytes += bytes;
      pthread_mutex_unlock(&d->trim_lock);
      mm_log("mali-metal: tiler heap: %u MiB given back (%s; MM_IDLE_HEAP=1); the next render pass makes it again",
             (unsigned)(bytes >> 20), why);
   }
   return bytes;
}

uint64_t
mm_objects_trim(NmbDevice *d, const char *why)
{
   const uint64_t caches = mo_trim_keep(d, why, 0, 0);
   return caches + mo_heap_give_back(d, why);
}

void
mo_res_cache_finish(NmbDevice *d)
{
   struct mo_res_cache *c = &d->res_cache;
   for (unsigned i = 0; i < c->count; i++)
      d->gpu->ops->bo_free(d->gpu->impl, &c->bos[i]);
   free(c->bos);
   c->bos = NULL;
   c->count = c->cap = 0;
   c->bytes = 0;
   pthread_mutex_destroy(&c->lock);
}

void
mm_objects_bo_cache_stats(NmbDevice *d, struct mm_bo_cache_stats *out)
{
   mm_device_bo_cache_stats(d->dev, out);
}

void
mm_objects_res_cache_stats(NmbDevice *d, struct mm_bo_cache_stats *out)
{
   struct mo_res_cache *c = &d->res_cache;
   pthread_mutex_lock(&c->lock);
   *out = (struct mm_bo_cache_stats){c->creates, c->reuses, c->trims, c->bytes, c->count};
   pthread_mutex_unlock(&c->lock);
}

void
mm_objects_bo_cache_limit(NmbDevice *d, uint64_t bytes)
{
   mm_device_bo_cache_limit(d->dev, bytes);
   struct mo_res_cache *c = &d->res_cache;
   struct mm_bo trimmed[64];
   unsigned nt = 0;
   pthread_mutex_lock(&c->lock);
   c->limit = bytes;
   while (c->count && c->bytes > c->limit) {
      struct mm_bo old = c->bos[0];
      c->bytes -= old.size;
      memmove(&c->bos[0], &c->bos[1], (c->count - 1) * sizeof(*c->bos));
      c->count--;
      c->trims++;
      if (nt < sizeof(trimmed) / sizeof(trimmed[0]))
         trimmed[nt++] = old;
      else
         d->gpu->ops->bo_free(d->gpu->impl, &old);
   }
   pthread_mutex_unlock(&c->lock);
   for (unsigned i = 0; i < nt; i++)
      d->gpu->ops->bo_free(d->gpu->impl, &trimmed[i]);
}
