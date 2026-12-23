/* SPDX-License-Identifier: MIT */
/* Events, shared ones too, and the waits and signals between passes. */
#include "queue/queue.h"
#include "blit/blit.h"

static void mo_event_set(NmbEvent *ev, uint64_t value);

/* What was recorded at pass boundary `at` (before pass `at`, after pass `at` - 1): event signals and waits and blits,
 * in the order recorded. False when a blit failed (its error is the command buffer's). */
bool
mo_event_ops(NmbCommandBuffer *cb, unsigned at)
{
   unsigned i = 0, j = 0;
   while (i < cb->nr_event_ops || j < cb->nr_blits) {
      const bool ev = j == cb->nr_blits || (i < cb->nr_event_ops && cb->event_ops[i].seq < cb->blits[j].seq);
      if (!ev) {
         const struct mmd_blit_op *b = &cb->blits[j++];
         if (b->at == at && !mo_blit_run(cb->queue->device, b)) {
            snprintf(cb->error, sizeof(cb->error), "%s", mm_last_error());
            return false;
         }
         continue;
      }
      const struct mmd_event_op *op = &cb->event_ops[i++];
      if (op->at != at)
         continue;
      if (op->signal) {
         mo_event_set(op->event, op->value);
      } else {
         NmbQueue *q = cb->queue;
         if (mo_tls_queue == q)
            mo_state(q, mo_tls_role, MO_EVENT_WAIT, cb->ticket);
         pthread_mutex_lock(&op->event->lock);
         while (op->event->value < op->value)
            pthread_cond_wait(&op->event->changed, &op->event->lock);
         pthread_mutex_unlock(&op->event->lock);
         if (mo_tls_queue == q)
            mo_state(q, mo_tls_role, MO_SUBMITTING, cb->ticket);
      }
   }
   return true;
}

static bool
mo_event_op(NmbCommandBuffer *cb, NmbEvent *ev, uint64_t value, bool signal)
{
   if (cb->committed || cb->open || !ev || cb->nr_event_ops == MMD_MAX_EVENT_OPS) {
      MMD_REFUSE("mali-metal: not supported: an event %s %s (after commit, inside an encoder, or a ninth)",
                 signal ? "signal" : "wait", cb->nr_event_ops == MMD_MAX_EVENT_OPS ? "past eight" : "here");
      return false;
   }
   cb->event_ops[cb->nr_event_ops++] = (struct mmd_event_op){ev, value, cb->nr_passes, signal, cb->seq++};
   return true;
}

bool
mmd_command_buffer_signal_event(NmbCommandBuffer *cb, NmbEvent *ev, uint64_t value)
{
   return mo_event_op(cb, ev, value, true);
}

bool
mmd_command_buffer_wait_event(NmbCommandBuffer *cb, NmbEvent *ev, uint64_t value)
{
   return mo_event_op(cb, ev, value, false);
}

NmbEvent *
mmd_event_new(NmbDevice *d, bool shared)
{
   (void)d;
   NmbEvent *ev = calloc(1, sizeof(*ev));
   if (!ev) {
      MMD_REFUSE("mali-metal: out of memory");
      return NULL;
   }
   ev->shared = shared;
   pthread_mutex_init(&ev->lock, NULL);
   pthread_cond_init(&ev->changed, NULL);
   return ev;
}

void
mmd_event_release(NmbEvent *ev)
{
   if (!ev)
      return;
   for (struct mmd_listener *l = ev->listeners, *n; l; l = n) {
      n = l->next;
      free(l);
   }
   pthread_mutex_destroy(&ev->lock);
   pthread_cond_destroy(&ev->changed);
   free(ev);
}

uint64_t
mmd_shared_event_value(const NmbEvent *ev)
{
   NmbEvent *e = (NmbEvent *)ev;
   pthread_mutex_lock(&e->lock);
   const uint64_t v = e->value;
   pthread_mutex_unlock(&e->lock);
   return v;
}

struct mo_notify {
   void (*handler)(void *, uint64_t);
   void *context;
   uint64_t value;
};

static void *
mo_notify_thread(void *arg)
{
   struct mo_notify n = *(struct mo_notify *)arg;
   free(arg);
   n.handler(n.context, n.value);
   return NULL;
}

/* A listener's handler on a thread of its own (the bridge's listener thread), never on the signaller's. */
static void
mo_notify(void (*handler)(void *, uint64_t), void *context, uint64_t value)
{
   struct mo_notify *n = malloc(sizeof(*n));
   pthread_t t;
   pthread_attr_t a;
   if (!n)
      return;
   *n = (struct mo_notify){handler, context, value};
   pthread_attr_init(&a);
   pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
   if (pthread_create(&t, &a, mo_notify_thread, n) != 0) {
      free(n);
      handler(context, value); /* no thread: late is better than never */
   }
   pthread_attr_destroy(&a);
}

static void
mo_event_set(NmbEvent *ev, uint64_t value)
{
   struct mmd_listener *fire = NULL;
   pthread_mutex_lock(&ev->lock);
   ev->value = value;
   pthread_cond_broadcast(&ev->changed);
   for (struct mmd_listener **l = &ev->listeners; *l;) {
      if ((*l)->value <= value) {
         struct mmd_listener *f = *l;
         *l = f->next;
         f->next = fire;
         fire = f;
      } else {
         l = &(*l)->next;
      }
   }
   pthread_mutex_unlock(&ev->lock);
   for (struct mmd_listener *f = fire, *n; f; f = n) {
      n = f->next;
      mo_notify(f->handler, f->context, value);
      free(f);
   }
}

bool
mmd_shared_event_set_value(NmbEvent *ev, uint64_t value)
{
   mo_event_set(ev, value);
   return true;
}

bool
mmd_shared_event_wait(NmbEvent *ev, uint64_t value, uint64_t timeout_ms)
{
   struct timespec until;
   clock_gettime(CLOCK_REALTIME, &until);
   until.tv_sec += (time_t)(timeout_ms / 1000);
   until.tv_nsec += (long)(timeout_ms % 1000) * 1000000;
   if (until.tv_nsec >= 1000000000) {
      until.tv_sec++;
      until.tv_nsec -= 1000000000;
   }
   pthread_mutex_lock(&ev->lock);
   int rc = 0;
   while (ev->value < value && rc == 0)
      rc = pthread_cond_timedwait(&ev->changed, &ev->lock, &until);
   const bool reached = ev->value >= value;
   pthread_mutex_unlock(&ev->lock);
   return reached;
}

bool
mmd_shared_event_notify(NmbEvent *ev, uint64_t value, void (*handler)(void *context, uint64_t value), void *context)
{
   struct mmd_listener *l = calloc(1, sizeof(*l));
   if (!l) {
      MMD_REFUSE("mali-metal: out of memory");
      return false;
   }
   pthread_mutex_lock(&ev->lock);
   if (ev->value >= value) {
      const uint64_t now = ev->value;
      pthread_mutex_unlock(&ev->lock);
      free(l);
      mo_notify(handler, context, now);
      return true;
   }
   *l = (struct mmd_listener){value, handler, context, ev->listeners};
   ev->listeners = l;
   pthread_mutex_unlock(&ev->lock);
   return true;
}
