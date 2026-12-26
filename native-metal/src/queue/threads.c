/* SPDX-License-Identifier: MIT */
/* The two threads of a queue: one submits, one waits and calls the handlers. And commit, which feeds them. */
#include "held/held.h"
#include "queue/queue.h"

/* On the completion thread, in commit order: the status, the completed handlers, then (released before it finished)
 * the command buffer's end. */
static void
mo_finish_cb(NmbCommandBuffer *cb, uint64_t status)
{
   NmbQueue *q = cb->queue;
   mo_scheduled(cb);
   if (cb->nr_passes > 0)
      mo_frame_record(q->device, cb);
   if (cb->submitted_passes > 0 || cb->nr_passes > 0)
      mo_perf_tick(q->device, false, true);
   mo_holds_end(&cb->holds); /* its passes are waited for: a program may keep the command buffer for as long as it likes */
   pthread_mutex_lock(&cb->lock);
   cb->gpu_end = mo_now();
   cb->status = status;
   pthread_cond_broadcast(&cb->done);
   pthread_mutex_unlock(&cb->lock);
   if (cb->nr_on_completed)
      mo_state(q, MO_ROLE_COMPLETE, MO_COMPLETED_HANDLERS, cb->ticket);
   for (unsigned i = 0; i < cb->nr_on_completed; i++)
      cb->on_completed[i](cb->on_completed_ctx[i]);
   pthread_mutex_lock(&cb->lock);
   cb->finished = true;
   const bool reap = cb->released;
   pthread_cond_broadcast(&cb->done);
   pthread_mutex_unlock(&cb->lock);
   if (reap)
      mo_cb_destroy(cb); /* may drop the queue's last reference: its threads then free it as they leave */
}

/* The submit thread may hand on more command buffers: one retired (its GPU work waited for). */
static void
mo_flow_release(NmbQueue *q)
{
   pthread_mutex_lock(&q->lock);
   q->in_complete--;
   pthread_cond_broadcast(&q->idle_cond);
   pthread_mutex_unlock(&q->lock);
}

static void *
mo_complete_thread(void *arg)
{
   NmbQueue *q = arg;
   struct mm_gpu *gpu = q->device->gpu;
   const bool fake = q->device->gpu->simulated;
   mo_tls_queue = q;
   mo_tls_role = MO_ROLE_COMPLETE;
   for (;;) {
      pthread_mutex_lock(&q->lock);
      while (!q->cmp_head && !q->stopping)
         pthread_cond_wait(&q->cmp_cond, &q->lock);
      NmbCommandBuffer *cb = q->cmp_head;
      if (!cb && q->stopping) {
         pthread_mutex_unlock(&q->lock);
         break;
      }
      q->cmp_head = cb->qnext;
      if (!q->cmp_head)
         q->cmp_tail = NULL;
      cb->qnext = NULL;
      pthread_mutex_unlock(&q->lock);

      mo_tls_ticket = cb->ticket;
      uint64_t status = cb->synced_status;
      if (!cb->ran_synced) {
         mo_state(q, MO_ROLE_COMPLETE, MO_GPU_WAIT, cb->ticket);
         bool hang_logged = false;
         status = mo_retire_passes(cb, gpu, fake, 0, cb->submitted_passes, cb->last_seqno, cb->has_gpu_wait,
                                   cb->submit_failed ? 5 : 4, &hang_logged);
         /* P8: its signals, now that its passes are done (mo_cb_signals_only) */
         if (cb->signals_after && status == 4) {
            for (unsigned at = 0; at <= cb->nr_passes; at++)
               if (!mo_event_ops(cb, at)) {
                  status = 5;
                  break;
               }
            pthread_mutex_lock(&mo_cpu.lock);
            mo_cpu.signals_after++;
            pthread_mutex_unlock(&mo_cpu.lock);
         }
      }
      /* its GPU work is done: the submit thread need not wait for its handlers (a completed handler that commits a
       * command buffer and waits for it to be scheduled would otherwise wait for itself) */
      const bool flow_after = mm_queue_mutation & MM_QM_FLOW_AFTER_HANDLERS;
      if (!flow_after)
         mo_flow_release(q);
      mo_finish_cb(cb, status);
      if (flow_after)
         mo_flow_release(q);
      mo_tls_ticket = 0;
      mo_state(q, MO_ROLE_COMPLETE, MO_IDLE, 0);
   }
   mo_tls_queue = NULL;
   mo_thread_leaves(q);
   return NULL;
}

static void
mo_run_synced_cb(NmbCommandBuffer *cb)
{
   NmbQueue *q = cb->queue;
   struct mm_gpu *gpu = q->device->gpu;
   const bool fake = q->device->gpu->simulated;
   const uint32_t limit = mm_switch_pass_limit();
   uint64_t status = 4;
   bool hang_logged = false;

   cb->gpu_start = mo_now();
   unsigned i = 0;
   while (i < cb->nr_passes && status == 4) {
      if (mo_waits_at(cb, i))
         mo_scheduled(cb);
      if (!mo_event_ops(cb, i)) {
         status = 5;
         break;
      }
      if (i >= limit) {
         if (i + 1 == cb->nr_passes)
            mo_scheduled(cb);
         i++;
         continue;
      }
      const unsigned first = i;
      unsigned seg_end = i;
      while (seg_end < cb->nr_passes && seg_end < limit) {
         seg_end++;
         if (seg_end == cb->nr_passes || mo_has_ops_at(cb, seg_end) || mo_pass_has_xr_write(&cb->passes[seg_end - 1]))
            break;
      }
      mo_sync_segment(cb, gpu, first, seg_end, false);
      uint64_t last_seqno = 0;
      bool has_seqno = false;
      while (i < seg_end) {
         uint64_t seqno = 0;
         if (!mo_submit_pass(cb, gpu, i, &seqno)) {
            status = 5;
            break;
         }
         last_seqno = seqno;
         has_seqno = true;
         i++;
      }
      if (status == 4 && i == cb->nr_passes)
         mo_scheduled(cb);
      status = mo_retire_passes(cb, gpu, fake, first, i, last_seqno, has_seqno, status, &hang_logged);
   }
   if (status == 4 && mo_waits_at(cb, cb->nr_passes))
      mo_scheduled(cb);
   if (status == 4 && !mo_event_ops(cb, cb->nr_passes))
      status = 5;
   mo_scheduled(cb);
   /* finished by the completion thread, in commit order, so that every completed handler runs there */
   cb->synced_status = status;
   cb->ran_synced = true;
}

static void *
mo_submit_thread(void *arg)
{
   NmbQueue *q = arg;
   struct mm_gpu *gpu = q->device->gpu;
   mo_tls_queue = q;
   mo_tls_role = MO_ROLE_SUBMIT;
   for (;;) {
      pthread_mutex_lock(&q->lock);
      while (!q->sub_head && !q->stopping)
         pthread_cond_wait(&q->sub_cond, &q->lock);
      NmbCommandBuffer *cb = q->sub_head;
      if (!cb && q->stopping) {
         pthread_mutex_unlock(&q->lock);
         break;
      }
      q->sub_head = cb->qnext;
      if (!q->sub_head)
         q->sub_tail = NULL;
      cb->qnext = NULL;
      cb->signals_after = mo_cb_signals_only(cb);
      const bool synced = !cb->signals_after && mo_cb_needs_sync_steps(cb);
      const double flow_t0 = mo_now();
      if (synced ? q->in_complete > 0 : q->in_complete >= MO_MAX_INFLIGHT_CBS) {
         q->flow_wait = true;
         q->flow_synced = synced;
         mo_state(q, MO_ROLE_SUBMIT, MO_FLOW_WAIT, cb->ticket);
         while (synced ? q->in_complete > 0 : q->in_complete >= MO_MAX_INFLIGHT_CBS)
            pthread_cond_wait(&q->idle_cond, &q->lock);
         q->flow_wait = false;
      }
      pthread_mutex_unlock(&q->lock);
      mo_tls_ticket = cb->ticket;
      mo_state(q, MO_ROLE_SUBMIT, MO_SUBMITTING, cb->ticket);

      if (synced) {
         const double run_t0 = mo_now();
         mo_run_synced_cb(cb);
         pthread_mutex_lock(&mo_cpu.lock);
         mo_cpu.synced++;
         if (cb->nr_blits)
            mo_cpu.synced_blits++;
         else if (cb->nr_event_ops)
            mo_cpu.synced_events++;
         else
            mo_cpu.synced_xr++;
         mo_cpu.flow_wait_us += (uint64_t)((run_t0 - flow_t0) * 1e6);
         mo_cpu.synced_run_us += (uint64_t)((mo_now() - run_t0) * 1e6);
         pthread_mutex_unlock(&mo_cpu.lock);
      } else {
         cb->gpu_start = mo_now();
         const uint32_t limit = mm_switch_pass_limit();
         const unsigned sync_end = cb->nr_passes < limit ? cb->nr_passes : limit;
         mo_sync_segment(cb, gpu, 0, sync_end, false);
         for (unsigned i = 0; i < cb->nr_passes; i++) {
            if (i >= limit)
               continue;
            uint64_t seqno = 0;
            if (!mo_submit_pass(cb, gpu, i, &seqno)) {
               cb->submit_failed = true;
               break;
            }
            cb->last_seqno = seqno;
            cb->has_gpu_wait = true;
            cb->submitted_passes = i + 1;
            mo_state(q, MO_ROLE_SUBMIT, MO_SUBMITTING, cb->ticket);
         }
         mo_scheduled(cb);
      }
      /* from here the completion thread owns it (it may destroy it, released, after its handlers) */
      pthread_mutex_lock(&q->lock);
      q->in_complete++;
      if (q->cmp_tail)
         q->cmp_tail->qnext = cb;
      else
         q->cmp_head = cb;
      q->cmp_tail = cb;
      pthread_cond_signal(&q->cmp_cond);
      pthread_mutex_unlock(&q->lock);
      mo_tls_ticket = 0;
      mo_state(q, MO_ROLE_SUBMIT, MO_IDLE, 0);
   }
   mo_tls_queue = NULL;
   mo_thread_leaves(q);
   return NULL;
}

/* With the queue's lock */
static bool
mo_queue_start_threads(NmbQueue *q)
{
   if (q->threads_started)
      return true;
   if (q->threads_failed)
      return false;
   q->threads_alive = 1;
   if (pthread_create(&q->sub_thread, NULL, mo_submit_thread, q) != 0) {
      q->threads_alive = 0;
      q->threads_failed = true;
      return false;
   }
   q->threads_alive = 2;
   if (pthread_create(&q->cmp_thread, NULL, mo_complete_thread, q) != 0) {
      q->threads_alive = 1;
      q->stopping = true;
      pthread_cond_broadcast(&q->sub_cond);
      pthread_mutex_unlock(&q->lock);
      pthread_join(q->sub_thread, NULL);
      pthread_mutex_lock(&q->lock);
      q->stopping = false;
      q->threads_failed = true;
      return false;
   }
   q->threads_started = true;
   return true;
}

bool
mmd_command_buffer_commit(NmbCommandBuffer *cb)
{
   if (cb->committed || cb->open) {
      MMD_REFUSE(MM_DRIVER ": commit of a committed command buffer or one with an open encoder");
      return false;
   }
   if (cb->nr_conv && !mo_conv_commit(cb)) /* G1: the stores its passes owe, passes at its end */
      return false;
   NmbQueue *q = cb->queue;
   mm_pass_barrier(); /* (what this thread wrote for the passes is out to the GPU before the submit thread has them) */
   mo_trim_commit(q->device);
   cb->t_commit = mo_now();
   cb->costs = mo_tls_costs;
   if (cb->nr_passes) {
      NmbDevice *d = q->device;
      pthread_mutex_lock(&d->stats_lock);
      cb->interval = d->ft_last_commit ? cb->t_commit - d->ft_last_commit : 0;
      d->ft_last_commit = cb->t_commit;
      pthread_mutex_unlock(&d->stats_lock);
   }
   cb->status = 2; /* committed */
   pthread_mutex_lock(&q->lock);
   if (!mo_queue_start_threads(q)) {
      pthread_mutex_unlock(&q->lock);
      pthread_mutex_lock(&cb->lock);
      cb->status = 5;
      cb->finished = true;
      pthread_cond_broadcast(&cb->done);
      pthread_mutex_unlock(&cb->lock);
      __atomic_store_n(&cb->committed, true, __ATOMIC_RELEASE);
      MMD_REFUSE(MM_DRIVER ": no completion thread");
      return false;
   }
   cb->ticket = ++q->next_ticket; /* from 1: a queue thread between command buffers works on ticket 0 */
   /* last: a handler of an earlier one may wait for it by now, and reads what is above */
   __atomic_store_n(&cb->committed, true, __ATOMIC_RELEASE);
   cb->qnext = NULL;
   if (q->sub_tail)
      q->sub_tail->qnext = cb;
   else
      q->sub_head = cb;
   q->sub_tail = cb;
   pthread_cond_signal(&q->sub_cond);
   pthread_mutex_unlock(&q->lock);
   return true;
}
