/* SPDX-License-Identifier: MIT */
/* Queues: what one is made of, what its threads say they do, and who frees it. */
#include "queue/queue.h"

_Thread_local NmbQueue *mo_tls_queue;  /* the queue whose thread this is */
_Thread_local enum mo_role mo_tls_role;
_Thread_local uint64_t mo_tls_ticket;  /* the command buffer that thread is working on */

const char *const mo_state_names[] = {
   "idle", "waiting for the completion thread to retire command buffers", "submitting passes",
   "waiting for an event", "waiting for the GPU", "running scheduled handlers", "running completed handlers",
   "waiting, in a handler, for a command buffer of its own queue"};

unsigned mm_queue_mutation;
static unsigned mo_queues_alive;

unsigned
mm_queues_alive(void)
{
   return __atomic_load_n(&mo_queues_alive, __ATOMIC_SEQ_CST);
}

uint64_t
mo_now_ns(void)
{
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* pthread_cond_timedwait for at most rel_ns (Darwin has no pthread_condattr_setclock: its relative wait instead) */
void
mo_cond_wait_ns(pthread_cond_t *c, pthread_mutex_t *m, uint64_t rel_ns)
{
#ifdef __APPLE__
   struct timespec ts = {(time_t)(rel_ns / 1000000000ull), (long)(rel_ns % 1000000000ull)};
   pthread_cond_timedwait_relative_np(c, m, &ts);
#else
   struct timespec ts;
   clock_gettime(CLOCK_REALTIME, &ts);
   uint64_t ns = (uint64_t)ts.tv_nsec + rel_ns % 1000000000ull;
   ts.tv_sec += (time_t)(rel_ns / 1000000000ull + ns / 1000000000ull);
   ts.tv_nsec = (long)(ns % 1000000000ull);
   pthread_cond_timedwait(c, m, &ts);
#endif
}

void
mo_state(NmbQueue *q, enum mo_role role, enum mo_state state, uint64_t ticket)
{
   const uint64_t now = mo_now_ns();
   __atomic_store_n(&q->state[role], (int)state, __ATOMIC_RELAXED);
   __atomic_store_n(&q->state_ticket[role], ticket, __ATOMIC_RELAXED);
   __atomic_store_n(&q->state_since[role], now, __ATOMIC_RELAXED);
   __atomic_store_n(&q->progress, now, __ATOMIC_RELEASE);
}

static void
mo_queue_free(NmbQueue *q)
{
   NmbDevice *d = q->device;
   pthread_mutex_destroy(&q->lock);
   pthread_cond_destroy(&q->sub_cond);
   pthread_cond_destroy(&q->cmp_cond);
   pthread_cond_destroy(&q->idle_cond);
   free(q);
   __atomic_sub_fetch(&mo_queues_alive, 1, __ATOMIC_SEQ_CST);
   mo_device_queue_gone(d);
}

/* A queue thread leaves its loop: when the queue's last reference went on one of its threads (self_reap), the last
 * thread out frees it. */
void
mo_thread_leaves(NmbQueue *q)
{
   pthread_mutex_lock(&q->lock);
   const bool reap = --q->threads_alive == 0 && q->self_reap;
   pthread_cond_broadcast(&q->idle_cond);
   pthread_mutex_unlock(&q->lock);
   if (reap)
      mo_queue_free(q);
}

void
mo_queue_unref(NmbQueue *q)
{
   if (!q)
      return;
   pthread_mutex_lock(&q->lock);
   const bool last = --q->refs == 0;
   const bool started = q->threads_started;
   const bool own = mo_tls_queue == q;
   if (last && started) {
      q->stopping = true;
      q->self_reap = own && !(mm_queue_mutation & MM_QM_UNREF_JOINS);
      pthread_cond_broadcast(&q->sub_cond);
      pthread_cond_broadcast(&q->cmp_cond);
   }
   if (last && started && own && (mm_queue_mutation & MM_QM_UNREF_JOINS)) {
      /* the mutation twin: wait for the threads to leave as a join would, this one included (it never does) */
      while (q->threads_alive)
         pthread_cond_wait(&q->idle_cond, &q->lock);
   }
   pthread_mutex_unlock(&q->lock);
   if (!last)
      return;
   if (started && own) {
      /* a handler dropped the last reference: this thread cannot join itself; the threads free the queue as they go */
      pthread_detach(q->sub_thread);
      pthread_detach(q->cmp_thread);
      return;
   }
   if (started) {
      pthread_join(q->sub_thread, NULL);
      pthread_join(q->cmp_thread, NULL);
   }
   mo_queue_free(q);
}

NmbQueue *
mmd_queue_new(NmbDevice *d)
{
   NmbQueue *q = calloc(1, sizeof(*q));
   if (!q) {
      MMD_REFUSE("mali-metal: out of memory");
      return NULL;
   }
   q->device = d;
   q->refs = 1;
   pthread_mutex_init(&q->lock, NULL);
   pthread_cond_init(&q->sub_cond, NULL);
   pthread_cond_init(&q->cmp_cond, NULL);
   pthread_cond_init(&q->idle_cond, NULL);
   pthread_mutex_lock(&d->life_lock);
   d->live_queues++;
   pthread_mutex_unlock(&d->life_lock);
   __atomic_add_fetch(&mo_queues_alive, 1, __ATOMIC_SEQ_CST);
   return q;
}

void
mmd_queue_release(NmbQueue *q)
{
   mo_queue_unref(q);
}
