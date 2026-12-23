/* SPDX-License-Identifier: MIT */
/* A render pass that goes on with an earlier one on the same attachments. */
#include "queue/queue.h"
#include "encode/encode.h"
#include "blit/blit.h"

/* ---- pass merging (MM_PASS_MERGE) ----------------------------------------------------------------------------
 * Core Animation ends and begins its passes on the drawable many times a frame: an offscreen pass (a shadow, a mask, a
 * blur level) between two of the drawable's makes the GPU write the whole drawable back and read it in again (the
 * pre-frame shader), and each pass is two more chains on the job slots. A render encoder begun on the attachments of
 * a pass ended in this command buffer, loading them (or not caring), continues that pass instead -- when nothing
 * recorded since needs the earlier pass first: no event op or CPU blit after it, no extended-range texture in either,
 * and no pass between touching memory the earlier pass or this one writes, nor writing what they read (their uses,
 * mm_pass_uses_conflict: the drawable sampled by a blur is a conflict). The merged pass runs after the passes between,
 * which is the order the reads and writes allowed anyway. */
int mm_pass_merge = -1;
#define MO_MERGE_WINDOW 12
enum { MO_MERGE_ATTACHMENTS, MO_MERGE_CLEAR, MO_MERGE_OPS, MO_MERGE_XR, MO_MERGE_CONFLICT, MO_MERGE_OTHER,
       MO_MERGE_ML_CLEAR, MO_MERGE_ML, MO_MERGE_USES, MO_MERGE_WHYS };
#define MO_MERGE_TELL 24

int
mo_pass_merge_mode(void)
{
   int m = __atomic_load_n(&mm_pass_merge, __ATOMIC_RELAXED);
   if (m < 0) {
      const char *v = getenv("MM_PASS_MERGE");
      m = v && v[0] >= '0' && v[0] <= '2' ? v[0] - '0' : 0;
      __atomic_store_n(&mm_pass_merge, m, __ATOMIC_RELAXED);
   }
   return m;
}

static bool
mo_ops_after(const NmbCommandBuffer *cb, unsigned k)
{
   for (unsigned i = 0; i < cb->nr_event_ops; i++)
      if (cb->event_ops[i].at > k)
         return true;
   for (unsigned i = 0; i < cb->nr_blits; i++)
      if (cb->blits[i].at > k)
         return true;
   return false;
}

/* E (just begun, its attachments noted) continues the latest pass on its attachments if it may (mode 2), or is
 * counted as if (mode 1). */
void
mo_pass_merge_try(NmbCommandBuffer *cb, NmbEncoder *e, int mode, uint64_t px)
{
   int k = -1;
   for (unsigned back = 1; back <= MO_MERGE_WINDOW && back <= cb->nr_passes; back++)
      if (mm_pass_same_targets(cb->passes[cb->nr_passes - back].pass, e->pass)) {
         k = (int)(cb->nr_passes - back);
         break;
      }
   int why = -1;
   if (k < 0) {
      why = MO_MERGE_ATTACHMENTS;
   } else {
      const struct mmd_pass *rec = &cb->passes[k];
      const char *no = mm_pass_why_not_continue(rec->pass, e->pass);
      if (no)
         why = !strcmp(no, "clear")                ? MO_MERGE_CLEAR
               : !strcmp(no, "memoryless cleared") ? MO_MERGE_ML_CLEAR
               : !strcmp(no, "memoryless")         ? MO_MERGE_ML
               : !strcmp(no, "uses")               ? MO_MERGE_USES
                                                   : MO_MERGE_OTHER;
      else if (rec->nr_xr || e->nr_xr)
         why = MO_MERGE_XR;
      else if (mo_ops_after(cb, (unsigned)k))
         why = MO_MERGE_OPS;
      for (unsigned j = (unsigned)k + 1; why < 0 && j < cb->nr_passes; j++) {
         if (cb->passes[j].nr_xr)
            why = MO_MERGE_XR;
         else if (mm_pass_uses_conflict(rec->pass, cb->passes[j].pass) ||
                  mm_pass_uses_conflict(e->pass, cb->passes[j].pass))
            why = MO_MERGE_CONFLICT;
      }
   }
   if (why < 0 && mode == 2) {
      struct mmd_pass rec = cb->passes[k];
      if (mm_pass_continue(rec.pass, e->pass)) {
         memmove(&cb->passes[k], &cb->passes[k + 1], (cb->nr_passes - (unsigned)k - 1) * sizeof(*cb->passes));
         cb->nr_passes--;
         e->pass = rec.pass; /* ended again by mmd_encoder_end, then the command buffer's last pass */
      } else {
         why = MO_MERGE_OTHER;
      }
   }
   pthread_mutex_lock(&mo_cpu.lock);
   const bool tell = k >= 0 && why >= 0 && mo_cpu.merge_told < MO_MERGE_TELL;
   if (tell)
      mo_cpu.merge_told++;
   if (k >= 0)
      mo_cpu.merge_candidates++;
   if (why >= 0) {
      mo_cpu.merge_not[why]++;
   } else {
      mo_cpu.merged++;
      mo_cpu.merged_px += px;
   }
   pthread_mutex_unlock(&mo_cpu.lock);
   if (tell) { /* the first refusals of a candidate, described: what to look at next */
      char a[256], b[256];
      mm_pass_describe_targets(cb->passes[k].pass, a, sizeof(a));
      mm_pass_describe_targets(e->pass, b, sizeof(b));
      mm_log(MM_DRIVER ": pass merge: not (%s): pass %d of %u, %s; then %s", mo_merge_why_names[why], k,
             cb->nr_passes, a, b);
   }
}
