/* SPDX-License-Identifier: MIT */
/* The log's line about where the time went, and the counters it is made of. */
#include "device/device.h"
#include "encode/encode.h"

_Thread_local struct mo_costs mo_tls_costs;

static const char *const mo_cpu_names[MO_CPU_KINDS] = {"conversion in", "conversion out", "blits on the CPU"};

struct mo_cpu_work mo_cpu = {.lock = PTHREAD_MUTEX_INITIALIZER};

const char *const mo_merge_why_names[MO_MERGE_WHYS_N] = {"no earlier pass on them", "cleared", "event op or CPU blit after it",
                                                  "extended-range texture", "a pass between touches its memory",
                                                  "other", "memoryless cleared", "memoryless differs", "uses unknown"};

void
mo_cpu_note(unsigned kind, double t0, uint64_t bytes, const char *what, uint64_t w, uint64_t h, uint64_t format)
{
   const uint64_t us = (uint64_t)((mo_now() - t0) * 1e6);
   pthread_mutex_lock(&mo_cpu.lock);
   mo_cpu.n[kind]++;
   mo_cpu.us[kind] += us;
   mo_cpu.bytes[kind] += bytes;
   if (us > mo_cpu.longest_us) {
      mo_cpu.longest_us = us;
      snprintf(mo_cpu.longest, sizeof(mo_cpu.longest), "%s %llux%llu format %llu", what, (unsigned long long)w,
               (unsigned long long)h, (unsigned long long)format);
   }
   pthread_mutex_unlock(&mo_cpu.lock);
}

void
mo_perf_tick(NmbDevice *d, bool force, bool count_frame)
{
   if (!d || d->gpu->simulated)
      return;
   const double now = mo_now();
   struct mm_gpu_stats cur = {0};
   double elapsed = 0;
   uint64_t frames = 0;
   struct mm_gpu_stats prev = {0};
   bool emit = false;

   pthread_mutex_lock(&d->stats_lock);
   if (count_frame)
      d->perf_frames++;
   if (!d->perf_t0)
      d->perf_t0 = now;
   elapsed = now - d->perf_t0;
   if (d->perf_frames > 0 && (force || elapsed >= 10.0)) {
      emit = true;
      frames = d->perf_frames;
      prev = d->perf_last;
      mm_gpu_get_stats(d->gpu, &cur);
      d->perf_last = cur;
      d->perf_frames = 0;
      d->perf_t0 = now;
   }
   pthread_mutex_unlock(&d->stats_lock);

   if (!emit)
      return;
   const double f = (double)frames;
   const uint64_t dc = cur.creates - prev.creates, dl = cur.closes - prev.closes;
   const uint64_t di = cur.imports - prev.imports, dh = cur.import_hits - prev.import_hits;
   const uint64_t ds = cur.submits - prev.submits, dw = cur.waits - prev.waits;
   const uint64_t dy = cur.host_syncs - prev.host_syncs, db = cur.host_sync_bytes - prev.host_sync_bytes;
   mm_log(MM_DRIVER ": perf (%.1f s, %llu frames): create %llu (%.1f/f), close %llu (%.1f/f), import %llu (%.1f/f, "
          "hits %llu), submit %llu (%.1f/f), wait %llu (%.1f/f), sync %llu (%.1f/f, %.1f KiB/f)",
          elapsed > 0 ? elapsed : 0.0, (unsigned long long)frames, (unsigned long long)dc, dc / f,
          (unsigned long long)dl, dl / f, (unsigned long long)di, di / f, (unsigned long long)dh,
          (unsigned long long)ds, ds / f, (unsigned long long)dw, dw / f, (unsigned long long)dy, dy / f,
          (double)db / 1024.0 / f);
   if (dc) {
      /* P8: what the creates were for */
      char ck[256];
      size_t ca = 0;
      for (unsigned k = 0; k < MM_BO_KINDS && ca < sizeof(ck); k++) {
         const uint64_t n = cur.creates_kind[k] - prev.creates_kind[k];
         if (n)
            ca += (size_t)snprintf(ck + ca, sizeof(ck) - ca, "%s%s %llu", ca ? ", " : "", mm_bo_kind_names[k],
                                   (unsigned long long)n);
      }
      mm_log(MM_DRIVER ": creates by kind: %s", ca ? ck : "none");
   }
   /* P5: what encoding cost, by the bytes it wrote and read (mm_draw_stats) */
   struct mm_draw_stats es, ep;
   mm_device_draw_stats(d->dev, &es);
   pthread_mutex_lock(&d->stats_lock);
   ep = d->perf_draw_last;
   d->perf_draw_last = es;
   pthread_mutex_unlock(&d->stats_lock);
   const double ndraws = es.draws > ep.draws ? (double)(es.draws - ep.draws) : 0.0;
   mm_log(MM_DRIVER ": encode (per frame): passes %.1f, draws %.1f, pass memory %.1f KiB (%.0f B/draw); constant copies "
          "%.1f (%.2f KiB, %.2f KiB out of buffers, %.1f unbounded); indices read %.2f KiB; pass memory zeroed %.1f KiB",
          (double)(es.passes - ep.passes) / f, ndraws / f, (double)(es.pass_bytes - ep.pass_bytes) / 1024.0 / f,
          ndraws > 0 ? (double)(es.pass_bytes - ep.pass_bytes) / ndraws : 0.0, (double)(es.ubo_copies - ep.ubo_copies) / f,
          (double)(es.ubo_copy_bytes - ep.ubo_copy_bytes) / 1024.0 / f,
          (double)(es.buffer_read_bytes - ep.buffer_read_bytes) / 1024.0 / f,
          (double)(es.ubo_unbounded - ep.ubo_unbounded) / f,
          (double)(es.index_read_bytes - ep.index_read_bytes) / 1024.0 / f,
          (double)(es.pass_zeroed - ep.pass_zeroed) / 1024.0 / f);
   /* P7: the completion thread's CPU work between passes */
   {
      static uint64_t last_n[MO_CPU_KINDS], last_us[MO_CPU_KINDS], last_bytes[MO_CPU_KINDS], last_synced, last_wc;
      static uint64_t last_gb, last_gp, last_why[3], last_fw, last_sr, last_sa;
      static uint64_t last_cl, last_cs, last_cc; /* G1: conversions as GPU passes, and their CPU fallbacks */
      uint64_t why[3], fw, sr, sa;
      uint64_t n[MO_CPU_KINDS], us[MO_CPU_KINDS], by[MO_CPU_KINDS], synced, wc, longest, gb, gp;
      char lw[96];
      pthread_mutex_lock(&mo_cpu.lock);
      for (unsigned k = 0; k < MO_CPU_KINDS; k++) {
         n[k] = mo_cpu.n[k] - last_n[k];
         us[k] = mo_cpu.us[k] - last_us[k];
         by[k] = mo_cpu.bytes[k] - last_bytes[k];
         last_n[k] = mo_cpu.n[k];
         last_us[k] = mo_cpu.us[k];
         last_bytes[k] = mo_cpu.bytes[k];
      }
      synced = mo_cpu.synced - last_synced;
      last_synced = mo_cpu.synced;
      wc = mo_cpu.wc_stores - last_wc;
      last_wc = mo_cpu.wc_stores;
      longest = mo_cpu.longest_us;
      gb = mo_cpu.gpu_blits - last_gb;
      gp = mo_cpu.gpu_passes - last_gp;
      last_gb = mo_cpu.gpu_blits;
      last_gp = mo_cpu.gpu_passes;
      const uint64_t now_why[3] = {mo_cpu.synced_blits, mo_cpu.synced_events, mo_cpu.synced_xr};
      for (unsigned k = 0; k < 3; k++) {
         why[k] = now_why[k] - last_why[k];
         last_why[k] = now_why[k];
      }
      sa = mo_cpu.signals_after - last_sa;
      last_sa = mo_cpu.signals_after;
      fw = mo_cpu.flow_wait_us - last_fw;
      sr = mo_cpu.synced_run_us - last_sr;
      last_fw = mo_cpu.flow_wait_us;
      last_sr = mo_cpu.synced_run_us;
      uint64_t cl, cs, cc;
      mm_conv_counts(&cl, &cs, &cc);
      const uint64_t dcl = cl - last_cl, dcs = cs - last_cs, dcc = cc - last_cc;
      last_cl = cl, last_cs = cs, last_cc = cc;
      snprintf(lw, sizeof(lw), "%s", longest ? mo_cpu.longest : "none");
      mo_cpu.longest_us = 0;
      pthread_mutex_unlock(&mo_cpu.lock);
      mm_log(MM_DRIVER ": cpu between passes (per frame): %s %.1f (%.2f ms, %.0f KiB), %s %.1f (%.2f ms, %.0f KiB read, "
             "%llu from write-combined memory), %s %.1f (%.2f ms, %.0f KiB); blits on the GPU %.1f (%.1f passes); "
             "synced command buffers %.1f (blits %.1f, events %.1f, XR/YCbCr stores %.1f; waited for the earlier ones "
             "%.2f ms, ran %.2f ms); signals after the passes, not synced %.1f; conversions as GPU passes %.1f in, "
             "%.1f out (CPU fallbacks %.1f); longest %.1f ms (%s)",
             mo_cpu_names[MO_CPU_LOAD], n[0] / f, us[0] / 1e3 / f, by[0] / 1024.0 / f, mo_cpu_names[MO_CPU_STORE],
             n[1] / f, us[1] / 1e3 / f, by[1] / 1024.0 / f, (unsigned long long)wc, mo_cpu_names[MO_CPU_BLIT], n[2] / f,
             us[2] / 1e3 / f, by[2] / 1024.0 / f, gb / f, gp / f, synced / f, why[0] / f, why[1] / f, why[2] / f,
             fw / 1e3 / f, sr / 1e3 / f, sa / f, dcl / f, dcs / f, dcc / f, longest / 1e3, lw);
   }
   /* MM_PASS_MERGE: what merged (or, count only, would have), and why the rest did not */
   if (__atomic_load_n(&mm_pass_merge, __ATOMIC_RELAXED) > 0) {
      static uint64_t last_c, last_m, last_px, last_not[MO_MERGE_WHYS_N];
      uint64_t c, m, px, no[MO_MERGE_WHYS_N];
      pthread_mutex_lock(&mo_cpu.lock);
      c = mo_cpu.merge_candidates - last_c;
      m = mo_cpu.merged - last_m;
      px = mo_cpu.merged_px - last_px;
      last_c = mo_cpu.merge_candidates;
      last_m = mo_cpu.merged;
      last_px = mo_cpu.merged_px;
      for (unsigned k = 0; k < MO_MERGE_WHYS_N; k++) {
         no[k] = mo_cpu.merge_not[k] - last_not[k];
         last_not[k] = mo_cpu.merge_not[k];
      }
      pthread_mutex_unlock(&mo_cpu.lock);
      char nots[400];
      size_t at = 0;
      for (unsigned k = 0; k < MO_MERGE_WHYS_N && at < sizeof(nots); k++)
         if (no[k])
            at += (size_t)snprintf(nots + at, sizeof(nots) - at, "%s%s %.1f", at ? ", " : "", mo_merge_why_names[k],
                                   no[k] / f);
      mm_log(MM_DRIVER ": pass merge %s (per frame): candidates %.1f, merged %.1f (%.2f Mpx of writeback and reload "
             "saved); not: %s",
             __atomic_load_n(&mm_pass_merge, __ATOMIC_RELAXED) == 2 ? "on" : "counted only", c / f, m / f,
             (double)px / 1e6 / f, at ? nots : "none");
   }
   /* P3: where the memory is, and whether any pass's memory changed under it */
   char kinds[400];
   size_t at = 0;
   uint64_t nb = 0, bytes = 0;
   for (unsigned k = 0; k < MM_BO_KINDS; k++) {
      nb += cur.live_bos[k];
      bytes += cur.live_bytes[k];
      if (cur.live_bos[k] && at < sizeof(kinds))
         at += (size_t)snprintf(kinds + at, sizeof(kinds) - at, "%s%s %llu (%.1f MiB)", at ? ", " : "",
                                mm_bo_kind_names[k], (unsigned long long)cur.live_bos[k],
                                (double)cur.live_bytes[k] / 1048576.0);
   }
   if (!at)
      kinds[0] = 0;
   struct mm_bo_cache_stats pc = {0}, rc = {0};
   mm_device_bo_cache_stats(d->dev, &pc);
   mm_objects_res_cache_stats(d, &rc);
   uint64_t owned = 0, put = 0, before = 0, queued = 0;
   mm_device_bo_cache_refusals(d->dev, &owned, &put);
   mm_objects_pass_changes(&before, &queued);
   uint64_t t_idle = 0, t_pressure = 0, t_bytes = 0;
   mm_objects_trim_stats(d, &t_idle, &t_pressure, &t_bytes);
   mm_log(MM_DRIVER ": memory: %llu buffers (%.1f MiB): %s; pass cache %u (%.1f MiB), resource cache %u (%.1f MiB); "
          "trims: idle %llu, pressure %llu (%.1f MiB); refused: owned twice %llu, put twice %llu; pass memory changed: "
          "before the submit %llu, while queued %llu",
          (unsigned long long)nb, (double)bytes / 1048576.0, kinds, pc.count, (double)pc.bytes / 1048576.0, rc.count,
          (double)rc.bytes / 1048576.0, (unsigned long long)t_idle, (unsigned long long)t_pressure,
          (double)t_bytes / 1048576.0, (unsigned long long)owned, (unsigned long long)put, (unsigned long long)before,
          (unsigned long long)queued);
   char heap_line[256];
   if (mm_device_heap_line(d->dev, heap_line, sizeof(heap_line)))
      mm_log("%s", heap_line);
   /* P4: why the imported memory synced this interval was synced */
   uint64_t why[MM_SYNC_WHYS], last[MM_SYNC_WHYS], max;
   unsigned max_k;
   pthread_mutex_lock(&d->imports_lock);
   memcpy(why, d->sync_why, sizeof(why));
   memcpy(last, d->sync_why_last, sizeof(last));
   memcpy(d->sync_why_last, d->sync_why, sizeof(why));
   max = d->sync_why_max;
   max_k = d->sync_why_max_k;
   const struct mm_range max_use = d->sync_why_max_use;
   d->sync_why_max = 0;
   pthread_mutex_unlock(&d->imports_lock);
   char wl[600];
   size_t wa = 0;
   for (unsigned k = 0; k < MM_SYNC_WHYS && wa < sizeof(wl); k++)
      wa += (size_t)snprintf(wl + wa, sizeof(wl) - wa, "%s%s %.1f", k == 0 ? "before the submit: " : k == MM_SYNC_AFTER_ALL ? "; after the wait: " : ", ",
                             mm_sync_why_names[k], (double)(why[k] - last[k]) / 1024.0 / f);
   /* P8: and which binding gave it most of those bytes (a range is named for the largest single use merged in it) */
   char mu[160] = "";
   if (max && max_use.big)
      snprintf(mu, sizeof(mu), "; most of it (%.1f KiB) in a range named for %s %u (%.1f KiB from that use)",
               (double)max_use.size / 1024.0, max_use.kind < MM_USE_KINDS ? mm_use_kind_names[max_use.kind] : "?",
               max_use.slot, (double)max_use.big / 1024.0);
   mm_log(MM_DRIVER ": sync why (KiB/f): %s; largest one buffer %.1f KiB (%s%s)", wl, (double)max / 1024.0,
          max ? mm_sync_why_names[max_k] : "none", mu);
   /* P10b: where each frame's time went (command buffers with passes), and the longest gaps between their commits */
   struct mm_frame_timing ft;
   mm_objects_frame_timing(d, &ft, true);
   if (ft.n) {
      char tl[900];
      size_t ta = 0;
      for (unsigned k = 0; k < MM_FT_PHASES && ta < sizeof(tl); k++)
         ta += (size_t)snprintf(tl + ta, sizeof(tl) - ta, "%s%s %.1f/%.1f/%.1f",
                                k == 0 ? "" : k == MM_FT_CREATE ? "; its thread's driver calls: " : ", ", mm_ft_names[k],
                                ft.p50[k], ft.p95[k], ft.max[k]);
      mm_log(MM_DRIVER ": frame timing (ms, p50/p95/max of %u command buffers with passes, passes each p50 %u max %u, "
             "two SUBMITs a pass): %s; commits apart in refreshes: under 0.5 %u, 1 %u, 2 %u, 3+ %u",
             ft.n, ft.passes_p50, ft.passes_max, tl, ft.vsyncs[0], ft.vsyncs[1], ft.vsyncs[2], ft.vsyncs[3]);
      char sl[900];
      size_t sa = 0;
      for (unsigned i = 0; i < ft.nslow && sa < sizeof(sl); i++) {
         const struct mm_frame_record *r = &ft.slow[i];
         sa += (size_t)snprintf(sl + sa, sizeof(sl) - sa,
                                "%s%.1f since the last commit: %u passes, new to commit %.1f (creates %u in %.1f, imports %u in "
                                "%.1f, compiles %u in %.1f), queued %.1f, cache sync %.1f, submits %.1f, scheduled to done "
                                "%.1f, waitUntilScheduled %.1f",
                                i ? "; " : "", r->ms[MM_FT_INTERVAL], r->passes, r->ms[MM_FT_ENCODE], r->creates,
                                r->ms[MM_FT_CREATE], r->imports, r->ms[MM_FT_IMPORT], r->compiles, r->ms[MM_FT_COMPILE],
                                r->ms[MM_FT_QUEUED], r->ms[MM_FT_SYNC], r->ms[MM_FT_SUBMIT], r->ms[MM_FT_GPU],
                                r->ms[MM_FT_WAIT]);
      }
      if (ft.nslow)
         mm_log(MM_DRIVER ": slowest gaps (ms): %s", sl);
   }
}

const char *const mm_sync_why_names[MM_SYNC_WHYS] = {
   [MM_SYNC_BEFORE_ALL] = "everything",
   [MM_SYNC_BEFORE_PLAIN] = "plain buffers",
   [MM_SYNC_BEFORE_EXPOSED] = "CPU-reachable IOSurfaces",
   [MM_SYNC_BEFORE_SMALL] = "IOSurfaces under 1 MiB",
   [MM_SYNC_BEFORE_DIRTY] = "IOSurfaces the CPU wrote",
   [MM_SYNC_AFTER_ALL] = "everything",
   [MM_SYNC_AFTER_PLAIN] = "plain buffers",
   [MM_SYNC_AFTER_EXPOSED] = "CPU-reachable IOSurfaces",
   [MM_SYNC_AFTER_FIRST_WRITES] = "IOSurfaces' first writes",
};

void
mm_objects_sync_why(NmbDevice *d, uint64_t out[MM_SYNC_WHYS])
{
   pthread_mutex_lock(&d->imports_lock);
   memcpy(out, d->sync_why, sizeof(d->sync_why));
   pthread_mutex_unlock(&d->imports_lock);
}

/* P4: `bytes` of buffer b maintained for reason k (imports_lock held) */
void
mo_sync_why_add(NmbDevice *d, unsigned k, uint64_t bytes, const struct mm_range *use)
{
   if (mm_cache_mutation & 8)
      k = k >= MM_SYNC_AFTER_ALL ? MM_SYNC_AFTER_ALL : MM_SYNC_BEFORE_ALL;
   d->sync_why[k] += bytes;
   if (bytes > d->sync_why_max) {
      d->sync_why_max = bytes;
      d->sync_why_max_k = k;
      d->sync_why_max_use = use ? *use : (struct mm_range){0};
   }
}

void
mm_objects_sync_largest(NmbDevice *d, uint64_t *bytes, struct mm_range *use, bool reset)
{
   pthread_mutex_lock(&d->imports_lock);
   *bytes = d->sync_why_max;
   *use = d->sync_why_max_use;
   if (reset) {
      d->sync_why_max = 0;
      d->sync_why_max_use = (struct mm_range){0};
   }
   pthread_mutex_unlock(&d->imports_lock);
}

void
mm_objects_perf_report(NmbDevice *d)
{
   mo_perf_tick(d, true, false);
}

void
mm_objects_draw_stats(NmbDevice *d, struct mm_draw_stats *out)
{
   memset(out, 0, sizeof(*out));
   if (d)
      mm_device_draw_stats(d->dev, out);
}

void
mm_objects_encoder_stats(struct NmbEncoder *e, struct mm_pass_stats *out)
{
   memset(out, 0, sizeof(*out));
   if (e && e->pass)
      mm_pass_get_stats(e->pass, out);
}

void
mm_objects_cpu_stats(struct mm_cpu_stats *out)
{
   pthread_mutex_lock(&mo_cpu.lock);
   *out = (struct mm_cpu_stats){.cpu_blits = mo_cpu.n[MO_CPU_BLIT], .gpu_blits = mo_cpu.gpu_blits,
                                .gpu_passes = mo_cpu.gpu_passes, .synced = mo_cpu.synced};
   pthread_mutex_unlock(&mo_cpu.lock);
}
