/* SPDX-License-Identifier: MIT */
/* How long each command buffer took, by what it waited for. */
#include "queue/queue.h"

/* P10b: a finished command buffer with passes, for the frame timing line (mm_objects_frame_timing) */
unsigned mm_timing_mutation;

static float
mo_ms_clamp(double ms)
{
   return ms > 0 ? (float)ms : 0.0f;
}

void
mo_frame_record(NmbDevice *d, NmbCommandBuffer *cb)
{
   const double done = mo_now();
   pthread_mutex_lock(&cb->lock);
   const double wait = cb->wait;
   pthread_mutex_unlock(&cb->lock);
   const double sched = cb->t_sched ? cb->t_sched : done;
   const double start = cb->gpu_start && cb->gpu_start <= sched ? cb->gpu_start : sched;
   const double commit = cb->t_commit ? cb->t_commit : start;
   struct mm_frame_record r = {0};
   r.ms[MM_FT_ENCODE] = mo_ms_clamp((commit - cb->t_new) * 1e3);
   r.ms[MM_FT_QUEUED] = mo_ms_clamp((start - commit) * 1e3);
   r.ms[MM_FT_SYNC] = mo_ms_clamp(cb->sync_ms);
   r.ms[MM_FT_SUBMIT] = mo_ms_clamp((sched - start) * 1e3 - cb->sync_ms);
   r.passes = cb->nr_passes < 65535 ? (uint16_t)cb->nr_passes : 65535;
   r.ms[MM_FT_GPU] = mo_ms_clamp((done - sched) * 1e3);
   r.ms[MM_FT_TOTAL] = mo_ms_clamp((done - cb->t_new) * 1e3);
   r.ms[MM_FT_INTERVAL] = mo_ms_clamp(cb->interval * 1e3);
   r.ms[MM_FT_WAIT] = mo_ms_clamp(wait);
   r.ms[MM_FT_CREATE] = mo_ms_clamp(cb->costs.create);
   r.ms[MM_FT_IMPORT] = mo_ms_clamp(cb->costs.import);
   r.ms[MM_FT_COMPILE] = mo_ms_clamp(cb->costs.compile);
   r.creates = cb->costs.creates < 65535 ? (uint16_t)cb->costs.creates : 65535;
   r.imports = cb->costs.imports < 65535 ? (uint16_t)cb->costs.imports : 65535;
   r.compiles = cb->costs.compiles < 65535 ? (uint16_t)cb->costs.compiles : 65535;
   pthread_mutex_lock(&d->stats_lock);
   if (d->ft_n == d->ft_cap && d->ft_cap < 4096) {
      const unsigned cap = d->ft_cap ? d->ft_cap * 2 : 256;
      struct mm_frame_record *g = realloc(d->ft, cap * sizeof(*g));
      if (g) {
         d->ft = g;
         d->ft_cap = cap;
      }
   }
   if (d->ft_n < d->ft_cap)
      d->ft[d->ft_n++] = r;
   else
      d->ft_dropped++;
   pthread_mutex_unlock(&d->stats_lock);
}

static int
mo_cmp_float(const void *a, const void *b)
{
   const float x = *(const float *)a, y = *(const float *)b;
   return x < y ? -1 : x > y;
}

void
mm_objects_frame_timing(NmbDevice *d, struct mm_frame_timing *out, bool reset)
{
   memset(out, 0, sizeof(*out));
   pthread_mutex_lock(&d->stats_lock);
   const unsigned n = d->ft_n;
   struct mm_frame_record *r = n ? malloc(n * sizeof(*r)) : NULL;
   if (r)
      memcpy(r, d->ft, n * sizeof(*r));
   if (reset)
      d->ft_n = 0;
   pthread_mutex_unlock(&d->stats_lock);
   if (!r)
      return;
   out->n = n;
   float *v = malloc(n * sizeof(*v));
   for (unsigned k = 0; v && k < MM_FT_PHASES; k++) {
      for (unsigned i = 0; i < n; i++)
         v[i] = r[i].ms[k];
      qsort(v, n, sizeof(*v), mo_cmp_float);
      out->p50[k] = v[n / 2];
      out->p95[k] = v[(n * 95) / 100 < n ? (n * 95) / 100 : n - 1];
      out->max[k] = v[n - 1];
   }
   free(v);
   uint16_t *pc = malloc(n * sizeof(*pc));
   if (pc) {
      for (unsigned i = 0; i < n; i++)
         pc[i] = r[i].passes;
      for (unsigned i = 1; i < n; i++) /* (insertion sort: a few hundred) */
         for (unsigned j = i; j > 0 && pc[j - 1] > pc[j]; j--) {
            const uint16_t t = pc[j];
            pc[j] = pc[j - 1];
            pc[j - 1] = t;
         }
      out->passes_p50 = pc[n / 2];
      out->passes_max = pc[n - 1];
      free(pc);
   }
   for (unsigned i = 0; i < n; i++) {
      const float iv = r[i].ms[MM_FT_INTERVAL];
      if (iv <= 0)
         continue; /* (the first since the device was made) */
      const double refreshes = iv / (1000.0 / 60.0);
      out->vsyncs[refreshes < 0.5 ? 0 : refreshes < 1.5 ? 1 : refreshes < 2.5 ? 2 : 3]++;
      /* the slowest three gaps, longest first */
      unsigned at = out->nslow < 3 ? out->nslow : 3;
      while (at > 0 && out->slow[at - 1].ms[MM_FT_INTERVAL] < iv)
         at--;
      if (at < 3) {
         const unsigned last = out->nslow < 3 ? out->nslow : 2;
         for (unsigned j = last; j > at; j--)
            out->slow[j] = out->slow[j - 1];
         out->slow[at] = r[i];
         if (out->nslow < 3)
            out->nslow++;
      }
   }
   free(r);
}

const char *const mm_ft_names[MM_FT_PHASES] = {
   [MM_FT_ENCODE] = "new to commit",
   [MM_FT_QUEUED] = "queued",
   [MM_FT_SYNC] = "cache sync",
   [MM_FT_SUBMIT] = "submits",
   [MM_FT_GPU] = "scheduled to done",
   [MM_FT_TOTAL] = "new to done",
   [MM_FT_INTERVAL] = "since the last commit",
   [MM_FT_WAIT] = "waitUntilScheduled",
   [MM_FT_CREATE] = "creates",
   [MM_FT_IMPORT] = "imports",
   [MM_FT_COMPILE] = "compiles",
};
