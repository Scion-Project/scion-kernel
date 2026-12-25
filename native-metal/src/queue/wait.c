/* SPDX-License-Identifier: MIT */
/* Waiting for a command buffer, and the watchdog over it. */
#include "queue/queue.h"

/* With cb->lock: whether the command buffer is scheduled (or further), completed, or finished (its completed handlers
 * returned) */
static bool
mo_reached(const NmbCommandBuffer *cb, int what)
{
   return what == MO_FINISHED ? cb->finished : what == MO_COMPLETED ? cb->status >= 4 : cb->scheduled || cb->status >= 4;
}

/* A wait from a queue thread (a handler) that would wait for itself: not waited, said once a process. */
static void
mo_gave_up(const NmbCommandBuffer *cb, bool completed, const char *why)
{
   static int said;
   mm_set_error(MM_DRIVER ": a %s handler waited for command buffer %llu of its own queue to be %s, which %s: not "
                "waited", mo_tls_role == MO_ROLE_SUBMIT ? "scheduled" : "completed", (unsigned long long)cb->ticket,
                completed ? "completed" : "scheduled", why);
   if (!__atomic_exchange_n(&said, 1, __ATOMIC_SEQ_CST))
      mm_log("%s (in command buffer %llu's handler; said once)", mm_last_error(), (unsigned long long)mo_tls_ticket);
}

/* A wait on one of the queue's threads, from a handler, for a command buffer of that queue. The submit thread
 * schedules command buffers in commit order and the completion thread completes them in commit order, so what only
 * the waiting thread could bring about is not waited for: on the completion thread, any completion (it already set
 * the status of the one whose handlers run); on the submit thread, the scheduling of a later command buffer or the
 * completion of this or a later one. What the other thread brings about is waited for while that thread is not itself
 * blocked on this one (a wait of its own, or the submit thread waiting for the completion thread to retire). True when
 * it was reached. */
static bool
mo_wait_own(NmbCommandBuffer *cb, bool completed)
{
   NmbQueue *q = cb->queue;
   const enum mo_role role = mo_tls_role;
   const uint64_t cur = mo_tls_ticket;
   pthread_mutex_lock(&cb->lock);
   bool reached = mo_reached(cb, completed ? MO_COMPLETED : MO_SCHEDULED) || (!completed && role == MO_ROLE_SUBMIT && cb->sched_started);
   if (!reached && (mm_queue_mutation & MM_QM_HANDLER_WAITS_BLOCK)) { /* the mutation twin: wait as any thread */
      while (!mo_reached(cb, completed ? MO_COMPLETED : MO_SCHEDULED))
         pthread_cond_wait(&cb->done, &cb->lock);
      reached = true;
   }
   pthread_mutex_unlock(&cb->lock);
   if (reached)
      return true;
   if (completed && role == MO_ROLE_COMPLETE) {
      mo_gave_up(cb, completed, "only this thread completes");
      return false;
   }
   if (role == MO_ROLE_SUBMIT && (!completed || cb->ticket >= cur)) {
      mo_gave_up(cb, completed, "only this thread hands on");
      return false;
   }
   pthread_mutex_lock(&q->lock);
   q->blocked[role] = cb;
   q->blocked_completed[role] = completed;
   pthread_mutex_unlock(&q->lock);
   mo_state(q, role, MO_WAITING_OWN, cur);
   const enum mo_role other = role == MO_ROLE_SUBMIT ? MO_ROLE_COMPLETE : MO_ROLE_SUBMIT;
   bool stuck = false;
   for (;;) {
      /* the other thread waits for this one: in a handler's wait that has not been reached (the command buffer it
       * waits for cannot go meanwhile: only the completion thread destroys one, and that thread is one of the two
       * waiting), or (the submit thread) for retirements only the completion thread makes */
      pthread_mutex_lock(&q->lock);
      NmbCommandBuffer *ot = q->blocked[other];
      const bool oc = q->blocked_completed[other];
      stuck = role == MO_ROLE_COMPLETE && q->flow_wait &&
              (q->flow_synced ? q->in_complete > 0 : q->in_complete >= MO_MAX_INFLIGHT_CBS);
      pthread_mutex_unlock(&q->lock);
      if (ot && !stuck) {
         pthread_mutex_lock(&ot->lock);
         stuck = !mo_reached(ot, oc ? MO_COMPLETED : MO_SCHEDULED);
         pthread_mutex_unlock(&ot->lock);
      }
      pthread_mutex_lock(&cb->lock);
      reached = mo_reached(cb, completed ? MO_COMPLETED : MO_SCHEDULED);
      if (!reached && !stuck) {
         mo_cond_wait_ns(&cb->done, &cb->lock, 20000000ull); /* and look at the other thread again */
         reached = mo_reached(cb, completed ? MO_COMPLETED : MO_SCHEDULED);
      }
      pthread_mutex_unlock(&cb->lock);
      if (reached || stuck)
         break;
   }
   pthread_mutex_lock(&q->lock);
   q->blocked[role] = NULL;
   pthread_mutex_unlock(&q->lock);
   mo_state(q, role, role == MO_ROLE_SUBMIT ? MO_SCHEDULED_HANDLERS : MO_COMPLETED_HANDLERS, cur);
   if (!reached)
      mo_gave_up(cb, completed, "the other thread of the queue waits for this one");
   return reached;
}

static pthread_once_t mo_watchdog_once = PTHREAD_ONCE_INIT;
static uint64_t mo_watchdog_bound_ns;

static void
mo_watchdog_read(void)
{
   uint64_t ns = 5000000000ull;
   const char *v = getenv("MM_WATCHDOG_S");
   if (v && *v) {
      char *end;
      const double sec = strtod(v, &end);
      if (!*end && sec >= 0 && sec < 1e6)
         ns = (uint64_t)(sec * 1e9);
   }
   __atomic_store_n(&mo_watchdog_bound_ns, ns, __ATOMIC_SEQ_CST);
}

static uint64_t
mo_watchdog_ns(void)
{
   pthread_once(&mo_watchdog_once, mo_watchdog_read);
   return __atomic_load_n(&mo_watchdog_bound_ns, __ATOMIC_SEQ_CST);
}

void
mm_queue_watchdog_seconds(double seconds)
{
   pthread_once(&mo_watchdog_once, mo_watchdog_read);
   __atomic_store_n(&mo_watchdog_bound_ns, (uint64_t)(seconds * 1e9), __ATOMIC_SEQ_CST);
}

static void
mo_watchdog_fire(NmbCommandBuffer *cb, int what, uint64_t quiet_ns)
{
   static const char *const whats[] = {"scheduled", "completed", "finished (its completed handlers returned)"};
   static const char *const calls[] = {"command_buffer_wait_scheduled", "command_buffer_wait", "command_buffer_release"};
   static int fired;
   if (__atomic_exchange_n(&fired, 1, __ATOMIC_SEQ_CST))
      return;
   NmbQueue *q = cb->queue;
   const uint64_t now = mo_now_ns();
   pthread_mutex_lock(&q->lock);
   unsigned to_submit = 0, to_complete = 0;
   for (NmbCommandBuffer *c = q->sub_head; c; c = c->qnext)
      to_submit++;
   for (NmbCommandBuffer *c = q->cmp_head; c; c = c->qnext)
      to_complete++;
   const unsigned in_complete = q->in_complete;
   const uint64_t last_ticket = q->next_ticket;
   const bool blocked_sub = q->blocked[MO_ROLE_SUBMIT] != NULL, blocked_cmp = q->blocked[MO_ROLE_COMPLETE] != NULL;
   pthread_mutex_unlock(&q->lock);
   pthread_mutex_lock(&cb->lock);
   const uint64_t status = cb->status;
   const bool sched = cb->scheduled, sched_started = cb->sched_started;
   pthread_mutex_unlock(&cb->lock);
   mm_log(MM_DRIVER ": watchdog: a wait for command buffer %llu to be %s (status %llu, scheduled %d, handlers started "
          "%d) has seen its queue make no progress for %.1f s (MM_WATCHDOG_S=%.1f): the queue's threads",
          (unsigned long long)cb->ticket, whats[what], (unsigned long long)status, sched,
          sched_started, quiet_ns / 1e9, mo_watchdog_ns() / 1e9);
   static const char *const names[3] = {"", "submit", "completion"};
   for (int r = MO_ROLE_SUBMIT; r <= MO_ROLE_COMPLETE; r++) {
      const int st = __atomic_load_n(&q->state[r], __ATOMIC_RELAXED);
      const uint64_t t = __atomic_load_n(&q->state_ticket[r], __ATOMIC_RELAXED);
      const uint64_t since = __atomic_load_n(&q->state_since[r], __ATOMIC_RELAXED);
      mm_log(MM_DRIVER ": watchdog:   %s thread: %s, command buffer %llu, for %.1f s", names[r],
             st >= 0 && st <= MO_WAITING_OWN ? mo_state_names[st] : "?", (unsigned long long)t,
             since && now > since ? (now - since) / 1e9 : 0.0);
   }
   mm_log(MM_DRIVER ": watchdog:   %u to submit, %u to complete, %u not yet retired; last committed %llu; blocked in a "
          "handler's wait: submit %d, completion %d", to_submit, to_complete, in_complete,
          (unsigned long long)last_ticket, blocked_sub, blocked_cmp);
   char why[200];
   snprintf(why, sizeof(why), MM_DRIVER ": watchdog: command buffer %llu not %s, its queue still for %.1f s (a hang)",
            (unsigned long long)cb->ticket, whats[what], quiet_ns / 1e9);
   /* the marker first (the frontend's refusal hook writes it), then the end a failed command buffer has (N10) */
   mm_refuse_now(calls[what], why);
   const char *stay = getenv("MTL2_NATIVE_FAILED_EXIT");
   if (stay && !strcmp(stay, "0")) {
      mm_log(MM_DRIVER ": watchdog: MTL2_NATIVE_FAILED_EXIT=0: the process stays and waits on");
      return;
   }
   mm_log(MM_DRIVER ": watchdog: the process exits (status 70) so that it is started again (the frontend counts the "
          "hang as a strike: on " MM_DRIVER " again, unless it is the third in a row in one boot)");
   _exit(70);
}

/* How often the watchdog's wait looks at the queue, and the most that one look's time counts. A look that comes much later
 * than that says that the whole process was suspended (an app behind another one) or starved, and then the queue's threads
 * did not run either: that time is no hang (danstronics/ios27-s9plus-exynos, 25 December 2026). */
#define MO_WATCHDOG_LOOK_NS 500000000ull
#define MO_WATCHDOG_COUNTS_NS 600000000ull

/* A wait from any thread but the queue's own (backboardd's render thread): for as long as it takes while the queue
 * makes progress; once it has made none for MM_WATCHDOG_S (5 s; 0: never) of this process's running, the watchdog. */
void
mo_wait_watched(NmbCommandBuffer *cb, int what)
{
   NmbQueue *q = cb->queue;
   uint64_t bound = mo_watchdog_ns();
   uint64_t last = mo_now_ns(), still = 0;
   uint64_t seen = __atomic_load_n(&q->progress, __ATOMIC_ACQUIRE);
   pthread_mutex_lock(&cb->lock);
   while (!mo_reached(cb, what)) {
      if (!bound) {
         pthread_cond_wait(&cb->done, &cb->lock);
         continue;
      }
      const uint64_t now = mo_now_ns(), p = __atomic_load_n(&q->progress, __ATOMIC_ACQUIRE);
      const uint64_t gone = now - last;
      last = now;
      if (p != seen) {
         seen = p;
         still = 0;
      } else {
         still += gone < MO_WATCHDOG_COUNTS_NS || (mm_queue_mutation & MM_QM_SUSPENDED_COUNTS) ? gone : MO_WATCHDOG_COUNTS_NS;
      }
      if (still < bound) {
         const uint64_t left = bound - still;
         mo_cond_wait_ns(&cb->done, &cb->lock, left < MO_WATCHDOG_LOOK_NS ? left : MO_WATCHDOG_LOOK_NS);
         continue;
      }
      pthread_mutex_unlock(&cb->lock);
      mo_watchdog_fire(cb, what, still);
      bound = 0; /* it stayed (MTL2_NATIVE_FAILED_EXIT=0), or another wait fired it: wait on */
      pthread_mutex_lock(&cb->lock);
   }
   pthread_mutex_unlock(&cb->lock);
}

int
mmd_command_buffer_wait(NmbCommandBuffer *cb, uint64_t timeout_ms)
{
   (void)timeout_ms; /* the GPU's own end is the kernel's wait (a hung job fails the command buffer); the watchdog's */
   if (!__atomic_load_n(&cb->committed, __ATOMIC_ACQUIRE))
      return 1;
   if (mo_tls_queue == cb->queue) /* UINT64_MAX: native dispatch's release, which need not wait (release defers) */
      return timeout_ms == UINT64_MAX ? 1 : mo_wait_own(cb, true) ? 0 : 1;
   mo_wait_watched(cb, MO_COMPLETED);
   return 0;
}

bool
mmd_command_buffer_wait_scheduled(NmbCommandBuffer *cb)
{
   if (!__atomic_load_n(&cb->committed, __ATOMIC_ACQUIRE)) {
      MMD_REFUSE(MM_DRIVER ": waitUntilScheduled before commit");
      return false;
   }
   if (mo_tls_queue == cb->queue)
      return mo_wait_own(cb, false);
   /* until its scheduled handlers have run (on the submit thread), as Metal's does */
   const double t0 = mo_now();
   mo_wait_watched(cb, MO_SCHEDULED);
   const double waited = (mo_now() - t0) * 1e3;
   pthread_mutex_lock(&cb->lock);
   cb->wait += waited;
   pthread_mutex_unlock(&cb->lock);
   return true;
}
