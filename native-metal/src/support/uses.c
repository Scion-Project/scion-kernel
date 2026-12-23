/* SPDX-License-Identifier: MIT */
/* The memory a pass uses. */
#include <stdlib.h>

#include "mm_pass.h"
#include "support/uses.h"

static inline uint64_t
mo_min(uint64_t a, uint64_t b)
{
   return a < b ? a : b;
}

static inline uint64_t
mo_max(uint64_t a, uint64_t b)
{
   return a > b ? a : b;
}

static int
mm_cmp_range(const void *a, const void *b)
{
   const struct mm_range *ra = a, *rb = b;
   return ra->gpu < rb->gpu ? -1 : ra->gpu > rb->gpu ? 1 : 0;
}

const char *const mm_use_kind_names[MM_USE_KINDS] = {"target", "texture", "index buffer", "vertex buffer",
                                                     "vertex constant buffer", "fragment constant buffer",
                                                     "vertex device buffer", "fragment device buffer",
                                                     "compute buffer"};

/* P8: a merged range is named for the largest single use in it */
void
mm_range_take_why(struct mm_range *into, const struct mm_range *from)
{
   if (from->big > into->big) {
      into->big = from->big;
      into->kind = from->kind;
      into->slot = from->slot;
   }
}

void
mm_uses_merge(struct mm_uses *u)
{
   if (!u->dirty || u->nr <= 1) {
      u->dirty = false;
      return;
   }
   qsort(u->ranges, u->nr, sizeof(*u->ranges), mm_cmp_range);
   unsigned merged = 0;
   for (unsigned i = 0; i < u->nr; i++) {
      const struct mm_range r = u->ranges[i];
      if (merged && r.gpu <= u->ranges[merged - 1].gpu + u->ranges[merged - 1].size) {
         const uint64_t hi_prev = u->ranges[merged - 1].gpu + u->ranges[merged - 1].size;
         const uint64_t hi_cur = r.gpu + r.size;
         if (hi_cur > hi_prev)
            u->ranges[merged - 1].size = hi_cur - u->ranges[merged - 1].gpu;
         u->ranges[merged - 1].written |= r.written;
         mm_range_take_why(&u->ranges[merged - 1], &r);
      } else {
         u->ranges[merged++] = r;
      }
   }
   u->nr = merged;
   u->dirty = false;
}

void
mm_uses_add(struct mm_uses *u, uint64_t gpu, uint64_t size, bool written, unsigned kind, unsigned slot)
{
   const struct mm_range me = {.gpu = gpu, .size = size, .written = written, .kind = (uint8_t)kind,
                               .slot = (uint8_t)slot, .big = size};
   if (!gpu || !size || size > UINT64_MAX - gpu)
      return;
   if (u->nr) {
      if (u->nr <= 16 && !u->dirty) {
         for (unsigned i = 0; i < u->nr; i++) {
            struct mm_range *near = &u->ranges[i];
            if (gpu <= near->gpu + near->size && near->gpu <= gpu + size) {
               const uint64_t lo = mo_min(near->gpu, gpu), hi = mo_max(near->gpu + near->size, gpu + size);
               near->gpu = lo;
               near->size = hi - lo;
               near->written |= written;
               mm_range_take_why(near, &me);
               return;
            }
         }
      } else {
         struct mm_range *last = &u->ranges[u->nr - 1];
         if (gpu <= last->gpu + last->size && last->gpu <= gpu + size) {
            const uint64_t lo = mo_min(last->gpu, gpu), hi = mo_max(last->gpu + last->size, gpu + size);
            last->gpu = lo;
            last->size = hi - lo;
            last->written |= written;
            mm_range_take_why(last, &me);
            return;
         }
      }
   }
   if (u->nr == u->cap) {
      const unsigned cap = u->cap ? 2 * u->cap : 32;
      struct mm_range *grown = realloc(u->ranges, cap * sizeof(*grown));
      if (!grown) {
         u->all = true;
         return;
      }
      u->ranges = grown;
      u->cap = cap;
   }
   u->ranges[u->nr++] = me;
   if (u->nr > 16)
      u->dirty = true;
}

bool
mm_pass_uses_conflict(const struct mm_pass *a, const struct mm_pass *b)
{
   const struct mm_range *ra, *rb;
   bool all_a, all_b;
   const unsigned na = mm_pass_uses(a, &ra, &all_a), nb = mm_pass_uses(b, &rb, &all_b);
   if (all_a || all_b)
      return true;
   /* not sorted: a pass of up to 16 ranges keeps them in the order they came (mm_uses_add); a few dozen each */
   for (unsigned i = 0; i < na; i++)
      for (unsigned j = 0; j < nb; j++)
         if ((ra[i].written || rb[j].written) && ra[i].gpu < rb[j].gpu + rb[j].size && rb[j].gpu < ra[i].gpu + ra[i].size)
            return true;
   return false;
}
