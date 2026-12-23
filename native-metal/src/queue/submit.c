/* SPDX-License-Identifier: MIT */
/* A pass given to the GPU, waited for, and what is said when it does not come back. */
#include "held/held.h"
#include "queue/queue.h"
#include "blit/blit.h"

/* The completion thread: one per committed command buffer in M0 (M1: one per queue, waiting on the kernel's
 * job-done events). It submits the passes in order, waits for each, then runs the handlers. */
/* What the GPU left in a pass's job headers (MM_VERBOSE=1, mmtest --verbose): the phone's first runs said nothing. */
static void
mo_report_chain(const struct mm_pass *pass, const char *name, uint64_t first)
{
   struct mm_job_report jobs[64];
   const unsigned n = first ? mm_pass_job_reports(pass, first, jobs, 64) : 0;
   if (!first)
      fprintf(mm_verbose_out(), "mali-metal:   %s chain: none\n", name);
   for (unsigned j = 0; j < n; j++)
      fprintf(mm_verbose_out(), "mali-metal:   %s job %u at 0x%llx: type %u index %u, exception status 0x%02x (%s), first incomplete "
              "task %u, fault pointer 0x%llx\n", name, j, (unsigned long long)jobs[j].gpu, jobs[j].type, jobs[j].index,
              jobs[j].exception, mm_exception_name(jobs[j].exception), jobs[j].first_incomplete,
              (unsigned long long)jobs[j].fault);
}

static int mo_hang_reported; /* mm_pass_hang_report: the first unfinished pass of the process */

void
mm_hang_report_rearm(void)
{
   __atomic_store_n(&mo_hang_reported, 0, __ATOMIC_SEQ_CST);
}

static void
mo_report_pass(unsigned i, const struct mmd_pass *rec, bool submitted, uint64_t seqno, int waited)
{
   struct mm_pass_stats st;
   struct mm_rt_report rt;
   mm_pass_get_stats(rec->pass, &st);
   fprintf(mm_verbose_out(), "mali-metal: pass %u: %u draws, %u jobs; submit %s, seqno %llu; wait -> %d (0 done, 1 timed out, -1 "
           "failed)\n", i, st.draws, st.jobs, submitted ? "ok" : "FAILED", (unsigned long long)seqno, waited);
   if (mm_pass_rt_report(rec->pass, 0, &rt))
      fprintf(mm_verbose_out(), "mali-metal:   fbd 0x%llx: rt0 base 0x%llx, row stride %u, write enable %d, writeback format %u, "
              "internal format %u\n", (unsigned long long)st.fbd, (unsigned long long)rt.base, rt.row_stride,
              rt.write_enable, rt.writeback_format, rt.internal_format);
   mo_report_chain(rec->pass, "vertex/tiler", rec->vtc_jc);
   mo_report_chain(rec->pass, "fragment", rec->frag_jc);
   mm_pass_dump(rec->pass, mm_verbose_out());
   mm_verbose_check();
}

/* Whether a job of the pass did not complete. Only where the GPU writes the headers: the fake GPU runs nothing. */
static bool
mo_pass_faulted(const struct mmd_pass *rec, bool fake)
{
   if (fake)
      return false;
   return (rec->vtc_jc && mm_pass_chain_faulted(rec->pass, rec->vtc_jc)) ||
          (rec->frag_jc && mm_pass_chain_faulted(rec->pass, rec->frag_jc));
}

/* Scheduled, once: Metal's "handed to the GPU". The frontend's commitAndWaitUntilSubmitted -- Core Animation's server
 * commits a frame with it and only then names the surface in its swap -- is a commit and a wait for this, and the
 * kernel's present waits for the chains queued when the swap came (PRESENT.md: the GPU queue's last chain number). So it
 * comes once the last pass is submitted: every earlier pass is done by then (they run one at a time), the last is in the
 * kernel's queue, and the present waits for it. Before M4 it came before the first submit, and a swap could name a
 * surface none of whose passes the kernel had yet. It comes earlier only where waiting longer could deadlock: before a
 * wait for an event (the CPU may signal it once this command buffer is scheduled). Scheduled handlers still run before
 * the completed ones. */
void
mo_scheduled(NmbCommandBuffer *cb)
{
   pthread_mutex_lock(&cb->lock);
   const bool already = cb->sched_started;
   cb->sched_started = true;
   if (!already && cb->status < 3)
      cb->status = 3; /* scheduled */
   if (!already && mm_timing_mutation != 1)
      cb->t_sched = mo_now();
   pthread_mutex_unlock(&cb->lock);
   if (already)
      return;
   NmbQueue *q = cb->queue;
   const bool own = mo_tls_queue == q;
   if (own && cb->nr_on_scheduled)
      mo_state(q, mo_tls_role, MO_SCHEDULED_HANDLERS, cb->ticket);
   for (unsigned i = 0; i < cb->nr_on_scheduled; i++)
      cb->on_scheduled[i](cb->on_scheduled_ctx[i]);
   pthread_mutex_lock(&cb->lock);
   cb->scheduled = true;
   pthread_cond_broadcast(&cb->done);
   pthread_mutex_unlock(&cb->lock);
   if (own)
      mo_state(q, mo_tls_role, MO_SUBMITTING, cb->ticket);
}

/* an event wait recorded at AT (before pass AT; at nr_passes, after the last) */
bool
mo_waits_at(const NmbCommandBuffer *cb, unsigned at)
{
   for (unsigned i = 0; i < cb->nr_event_ops; i++)
      if (cb->event_ops[i].at == at && !cb->event_ops[i].signal)
         return true;
   return false;
}

bool
mo_has_ops_at(const NmbCommandBuffer *cb, unsigned at)
{
   for (unsigned i = 0; i < cb->nr_event_ops; i++)
      if (cb->event_ops[i].at == at)
         return true;
   for (unsigned i = 0; i < cb->nr_blits; i++)
      if (cb->blits[i].at == at)
         return true;
   return false;
}

bool
mo_pass_has_xr_write(const struct mmd_pass *rec)
{
   for (unsigned i = 0; i < rec->nr_xr; i++)
      if (rec->xr[i].store || rec->xr[i].discard)
         return true;
   return false;
}

bool
mo_cb_needs_sync_steps(const NmbCommandBuffer *cb)
{
   if (cb->nr_event_ops || cb->nr_blits)
      return true;
   for (unsigned i = 0; i < cb->nr_passes; i++)
      if (mo_pass_has_xr_write(&cb->passes[i]))
         return true;
   return false;
}

/* P8: a command buffer whose only steps are event signals (no wait, no blit, no XR write) needs nothing from the CPU
 * between its passes: it goes as a plain one, and the completion thread sets its events once its passes are done, in
 * order, before the flow lets a later synced command buffer start. Run synced (P7's, MM_QM_SIGNALS_SYNCED), the submit
 * thread waited for every earlier command buffer and then for this one's GPU work before it took the next: the next
 * frame's commitAndWaitUntilSubmitted waited for it. */
bool
mo_cb_signals_only(const NmbCommandBuffer *cb)
{
   if ((mm_queue_mutation & MM_QM_SIGNALS_SYNCED) || !cb->nr_event_ops || cb->nr_blits)
      return false;
   for (unsigned i = 0; i < cb->nr_event_ops; i++)
      if (!cb->event_ops[i].signal)
         return false;
   for (unsigned i = 0; i < cb->nr_passes; i++)
      if (mo_pass_has_xr_write(&cb->passes[i]))
         return false;
   return true;
}

int mm_pass_checks = -1;

bool
mo_pass_checks_on(void)
{
   if (mm_verbose)
      return true;
   int c = __atomic_load_n(&mm_pass_checks, __ATOMIC_RELAXED);
   if (c < 0) {
      const char *v = getenv("MM_PASS_CHECKS");
      c = v && v[0] && v[0] != '0' ? 1 : 0;
      __atomic_store_n(&mm_pass_checks, c, __ATOMIC_RELAXED);
   }
   return c != 0;
}

/* Submits pass `i` into the kernel's queue after any XR shadow load. */
/* P3: passes whose job headers read differently from what the encoder wrote: before the submit, after the wait */
static uint64_t mo_changed_before_submit, mo_changed_while_queued;
static unsigned mo_changed_logged;

static void
mo_pass_changed(const struct mmd_pass *rec, unsigned i, const NmbCommandBuffer *cb, bool queued)
{
   if (!mo_pass_checks_on())
      return;
   char first[320];
   const unsigned n = mm_pass_check_jobs(rec->pass, first, sizeof(first));
   if (!n)
      return;
   __atomic_fetch_add(queued ? &mo_changed_while_queued : &mo_changed_before_submit, 1, __ATOMIC_RELAXED);
   if (__atomic_fetch_add(&mo_changed_logged, 1, __ATOMIC_RELAXED) < 20)
      mm_log("mali-metal: pass memory changed %s: pass %u of %u of command buffer %llu, %u job headers: %s",
             queued ? "while queued (read after the wait)" : "between the pass's end and its submit", i, cb->nr_passes,
             (unsigned long long)cb->ticket, n, first);
}

void
mm_objects_pass_changes(uint64_t *before_submit, uint64_t *while_queued)
{
   if (before_submit)
      *before_submit = __atomic_load_n(&mo_changed_before_submit, __ATOMIC_RELAXED);
   if (while_queued)
      *while_queued = __atomic_load_n(&mo_changed_while_queued, __ATOMIC_RELAXED);
}

bool
mo_submit_pass(NmbCommandBuffer *cb, struct mm_gpu *gpu, unsigned i, uint64_t *seqno)
{
   if (mm_verbose) { /* N1d: what the headers say before the GPU has them (pan_jc_add_job leaves status 0) */
      mo_report_chain(cb->passes[i].pass, "before the submit: vertex/tiler", cb->passes[i].vtc_jc);
      mo_report_chain(cb->passes[i].pass, "before the submit: fragment", cb->passes[i].frag_jc);
   }
   mo_xr_pass(&cb->passes[i], false);
   mo_pass_changed(&cb->passes[i], i, cb, false);
   if (!gpu->ops->submit(gpu->impl, cb->passes[i].vtc_jc, cb->passes[i].frag_jc, seqno)) {
      snprintf(cb->error, sizeof(cb->error), "%s", mm_last_error());
      if (mm_verbose)
         mo_report_pass(i, &cb->passes[i], false, 0, -2);
      return false;
   }
   return true;
}

/* Waits once for a segment `[first, end)` whose passes chained in the kernel's queue, then syncs written ranges,
 * updates XR shadows, and checks every submitted pass's job headers for faults. */
uint64_t
mo_retire_passes(NmbCommandBuffer *cb, struct mm_gpu *gpu, bool fake, unsigned first, unsigned end, uint64_t last_seqno,
                 bool has_seqno, uint64_t status, bool *hang_logged)
{
   int waited = 0;
   if (has_seqno && !(mm_queue_mutation & MM_QM_SKIP_GPU_WAIT)) {
      waited = gpu->ops->wait(gpu->impl, last_seqno, UINT64_MAX);
      if (waited != 0 && status == 4) {
         snprintf(cb->error, sizeof(cb->error), "%s", mm_last_error());
         status = 5;
      }
   }
   if (has_seqno && waited == 0 && status == 4)
      mo_sync_segment(cb, gpu, first, end, true);
   for (unsigned i = first; i < end; i++) {
      mo_pass_changed(&cb->passes[i], i, cb, true);
      if (has_seqno && waited == 0 && status == 4)
         mo_xr_pass(&cb->passes[i], true);
      if (mm_verbose)
         mo_report_pass(i, &cb->passes[i], true, i + 1 == end ? last_seqno : 0, i + 1 == end ? waited : 0);
      if (status == 4 && mo_pass_faulted(&cb->passes[i], fake)) {
         snprintf(cb->error, sizeof(cb->error), "mali-metal: a job of pass %u did not complete (the hang report says which)",
                  i);
         status = 5;
      }
      if (status == 5 && has_seqno && !*hang_logged &&
          __atomic_fetch_add(&mo_hang_reported, 1, __ATOMIC_SEQ_CST) < mm_switch_hang_reports()) {
         *hang_logged = true;
         char what[96];
         snprintf(what, sizeof(what), "pass %u of %u of command buffer %llu", i, cb->nr_passes,
                  (unsigned long long)cb->ticket);
         mm_log("mali-metal: hang: %s (wait -> %d): %s", what, waited, cb->error);
         mm_pass_hang_report(cb->passes[i].pass, what, cb->passes[i].vtc_jc, cb->passes[i].frag_jc);
      }
   }
   return status;
}
