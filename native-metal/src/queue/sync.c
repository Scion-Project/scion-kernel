/* SPDX-License-Identifier: MIT */
/* Caches: which imported memory is written back before the GPU reads it, or dropped before the CPU does. */
#include "memory/memory.h"
#include "queue/queue.h"

/* Imported memory (IOSurfaces, no-copy buffers: cacheable pages the Mali does not snoop) around one pass: before the
 * submit every range it uses is cleaned (what the processors wrote reaches memory) and invalidated; after the wait the
 * ranges it wrote are invalidated (the processors read what the GPU wrote, not lines they held). DC CIVAC from EL0 runs
 * at about 10 GB/s on iOS 27 (N1e: 128 KiB in 13 us), so a full-screen target costs about half a millisecond a side. */
static int
mo_cmp_range(const void *a, const void *b)
{
   const struct mm_range *ra = a, *rb = b;
   return ra->gpu < rb->gpu ? -1 : ra->gpu > rb->gpu ? 1 : 0;
}

/* Maintains imported memory once for a whole contiguous GPU segment `[first, end)`: skips non-imported device buffers,
 * merges duplicate/overlapping ranges across passes in the segment, skips pre-submit clean on >= 1 MiB IOSurface
 * buffers that have no CPU writes since their last clean, and skips post-wait invalidate on IOSurface render targets
 * that are never CPU-exposed (getBytes invalidates on demand) once the GPU has written them MO_GPU_ONLY_AFTER times.
 *
 * N13, the post-wait side: another process reads some of the IOSurfaces this one renders with its CPU -- a screenshot
 * (a new surface the render server draws the display into, which SpringBoard encodes), a scene snapshot, a widget's
 * archive -- and calls nothing here. The Mali writes memory past the processors' caches; a line of the surface any
 * processor still holds (the kernel's zero fill of new pages, a reader's earlier read, a prefetch) would be read
 * instead of what the GPU wrote. DC CIVAC by address is broadcast to the inner-shareable domain and the caches are
 * physically tagged, so the writer's invalidate after the wait is the one that serves every reader: Apple's readers
 * (coherent GPUs) never do their own. The bridge invalidates every written surface after completion, but for one the
 * GPU has written more than 4 times in a row with no seed change (SWEET_MTL2_FLUSH=2: the swap chain, Core Animation's
 * own targets), then only every 64th time. Here: the first MO_GPU_ONLY_AFTER segments that write an IOSurface import
 * (since its import, or since this process wrote it) invalidate what they wrote; later ones do not -- the display's
 * swap-chain surfaces, written every frame, pay nothing in the steady state. (The bridge's every-64th refresh is left
 * out: a reader of a surface written for the 70th time gains nothing from a refresh at the 64th.) */
enum { MO_GPU_ONLY_AFTER = 4 };
static void
mo_sync_segment_run(NmbCommandBuffer *cb, struct mm_gpu *gpu, unsigned first, unsigned end, bool after)
{
   if (!gpu->sync_by_caller || !gpu->ops->sync || first >= end)
      return;
   NmbDevice *d = cb->queue->device;
   pthread_mutex_lock(&d->imports_lock);
   const bool has_imports = d->imports_head != NULL;
   pthread_mutex_unlock(&d->imports_lock);
   if (!has_imports)
      return;

   struct mm_range stack_in[64], stack_out[64];
   struct mm_range *in = stack_in, *out = stack_out;
   unsigned cap_in = 64, nr_in = 0, cap_out = 64, nr_out = 0;
   bool all = false;

   for (unsigned p = first; p < end && !all; p++) {
      const struct mm_range *ranges;
      bool pass_all = false;
      const unsigned n = mm_pass_uses(cb->passes[p].pass, &ranges, &pass_all);
      if (pass_all) {
         all = true;
         break;
      }
      for (unsigned i = 0; i < n; i++) {
         if (after && !ranges[i].written)
            continue;
         if (nr_in == cap_in) {
            const unsigned ncap = cap_in * 2;
            struct mm_range *g = in == stack_in ? malloc(ncap * sizeof(*g)) : realloc(in, ncap * sizeof(*g));
            if (!g) {
               all = true;
               break;
            }
            if (in == stack_in)
               memcpy(g, stack_in, nr_in * sizeof(*g));
            in = g;
            cap_in = ncap;
         }
         in[nr_in++] = ranges[i];
      }
   }
   if (all) {
      gpu->ops->sync(gpu->impl, NULL, 0);
      pthread_mutex_lock(&d->imports_lock);
      for (NmbBuffer *b = d->imports_head; b; b = b->imp_next) {
         mo_sync_why_add(d, after ? MM_SYNC_AFTER_ALL : MM_SYNC_BEFORE_ALL, b->bo.size, NULL);
         if (!after && b->is_iosurface && !b->cpu_exposed && b->length >= (1u << 20))
            b->cpu_dirty = false;
      }
      pthread_mutex_unlock(&d->imports_lock);
      if (in != stack_in)
         free(in);
      return;
   }
   if (!nr_in)
      return;

   qsort(in, nr_in, sizeof(*in), mo_cmp_range);
   unsigned merged = 0;
   for (unsigned i = 0; i < nr_in; i++) {
      if (merged && in[i].gpu <= in[merged - 1].gpu + in[merged - 1].size) {
         const uint64_t hi_prev = in[merged - 1].gpu + in[merged - 1].size;
         const uint64_t hi_cur = in[i].gpu + in[i].size;
         if (hi_cur > hi_prev)
            in[merged - 1].size = hi_cur - in[merged - 1].gpu;
         in[merged - 1].written |= in[i].written;
         mm_range_take_why(&in[merged - 1], &in[i]);
      } else {
         in[merged++] = in[i];
      }
   }

   pthread_mutex_lock(&d->imports_lock);
   for (NmbBuffer *b = d->imports_head; b; b = b->imp_next) {
      const bool iosurface_only = b->is_iosurface && !b->cpu_exposed;
      /* P7: a shadow's CPU writes are cleaned by the load that makes them; what a pass wrote is invalidated, always */
      if (b->shadow && (!after || mm_shadow_mutation == 2))
         continue;
      if (after ? iosurface_only && b->gpu_writes >= MO_GPU_ONLY_AFTER
                : (iosurface_only && b->length >= (1u << 20) && !b->cpu_dirty))
         continue;
      const uint64_t blo = b->bo.gpu, bhi = b->bo.gpu + b->bo.size;
      const unsigned why = !b->is_iosurface ? (after ? MM_SYNC_AFTER_PLAIN : MM_SYNC_BEFORE_PLAIN)
                           : b->cpu_exposed ? (after ? MM_SYNC_AFTER_EXPOSED : MM_SYNC_BEFORE_EXPOSED)
                           : after          ? MM_SYNC_AFTER_FIRST_WRITES
                           : b->length < (1u << 20) ? MM_SYNC_BEFORE_SMALL
                                                    : MM_SYNC_BEFORE_DIRTY;
      uint64_t why_bytes = 0, best_bytes = 0;
      struct mm_range best = {0};
      bool used = false;
      for (unsigned i = 0; i < merged; i++) {
         const uint64_t lo = in[i].gpu > blo ? in[i].gpu : blo;
         const uint64_t hi_r = in[i].gpu + in[i].size;
         const uint64_t hi = hi_r < bhi ? hi_r : bhi;
         if (lo >= hi)
            continue;
         /* the missed-write tests' twin: P10's way, a texture over a plain import cleaned only the first time */
         if (mm_tex_once_mutation && !after && !b->is_iosurface && in[i].kind == MM_USE_TEXTURE && b->tex_synced)
            continue;
         if (mm_tex_once_mutation && !after && !b->is_iosurface && in[i].kind == MM_USE_TEXTURE)
            b->tex_synced = true;
         used = true;
         why_bytes += hi - lo;
         if (hi - lo > best_bytes) {
            best_bytes = hi - lo;
            best = in[i];
            best.size = hi - lo; /* (its bytes in this buffer) */
         }
         if (nr_out == cap_out) {
            const unsigned ncap = cap_out * 2;
            struct mm_range *g = out == stack_out ? malloc(ncap * sizeof(*g)) : realloc(out, ncap * sizeof(*g));
            if (!g) {
               pthread_mutex_unlock(&d->imports_lock);
               gpu->ops->sync(gpu->impl, NULL, 0);
               if (in != stack_in)
                  free(in);
               if (out != stack_out)
                  free(out);
               return;
            }
            if (out == stack_out)
               memcpy(g, stack_out, nr_out * sizeof(*g));
            out = g;
            cap_out = ncap;
         }
         out[nr_out++] = (struct mm_range){.gpu = lo, .size = hi - lo, .written = in[i].written};
      }
      if (used)
         mo_sync_why_add(d, why, why_bytes, &best);
      if (used && !after && iosurface_only && b->length >= (1u << 20))
         b->cpu_dirty = false;
      if (used && after && iosurface_only)
         b->gpu_writes++;
   }
   pthread_mutex_unlock(&d->imports_lock);

   if (nr_out)
      gpu->ops->sync(gpu->impl, out, nr_out);
   if (in != stack_in)
      free(in);
   if (out != stack_out)
      free(out);
}

/* P10b: the time a command buffer's submit thread spends cleaning before its submits (cb->sync_ms) */
void
mo_sync_segment(NmbCommandBuffer *cb, struct mm_gpu *gpu, unsigned first, unsigned end, bool after)
{
   const double t0 = after ? 0 : mo_now();
   mo_sync_segment_run(cb, gpu, first, end, after);
   if (!after)
      cb->sync_ms += (mo_now() - t0) * 1e3;
}

unsigned mm_tex_once_mutation;
