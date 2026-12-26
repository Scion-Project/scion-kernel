/* SPDX-License-Identifier: MIT */
/* Queues, command buffers, passes and events. */
#ifndef NM_QUEUE_H
#define NM_QUEUE_H

#include "device/device.h"
#include "queue/holds.h"

struct mmd_xr_use;
struct mmd_blit_op;
struct mo_conv_cbt;

/* A queue runs its command buffers in commit order (Metal's guarantee): a persistent submit thread hands each pure-GPU
 * command buffer's passes to the kernel back-to-back without waits between them and fires its scheduled handlers as soon
 * as the last pass is queued, while a persistent complete thread waits once per GPU run off the render/submit path. */
#define MO_MAX_INFLIGHT_CBS 8
struct NmbQueue {
   NmbDevice *device;
   unsigned refs;
   pthread_mutex_t lock;
   pthread_cond_t sub_cond, cmp_cond, idle_cond;
   NmbCommandBuffer *sub_head, *sub_tail;
   NmbCommandBuffer *cmp_head, *cmp_tail;
   uint64_t next_ticket;
   unsigned in_complete; /* handed to the completion thread and not yet retired (their GPU work not waited for) */
   bool threads_started, threads_failed, stopping;
   pthread_t sub_thread, cmp_thread;
   unsigned threads_alive;
   bool self_reap; /* the last reference went on one of the queue's own threads: the last thread to leave frees it */
   /* A queue thread (by mo_role) blocked in a wait for one of this queue's command buffers, from a handler; the submit
    * thread waiting for the completion thread to retire command buffers (MO_MAX_INFLIGHT_CBS, or before a synced
    * one). With the queue's lock. mo_wait_own reads them to see a wait that could only end by its own thread. */
   NmbCommandBuffer *blocked[3]; /* what it waits for */
   bool blocked_completed[3];    /* ... to be completed (else scheduled) */
   bool flow_wait, flow_synced;  /* the submit thread's wait, for a synced command buffer (in_complete 0) */
   /* The watchdog's view (atomics): each thread's state (enum mo_state), its command buffer and since when; any change
    * of state is progress (CLOCK_MONOTONIC ns). */
   int state[3];
   uint64_t state_ticket[3], state_since[3];
   uint64_t progress;
};

/* MTLEvent and MTLSharedEvent within the process: a value, waiters, and listeners notified once on their own thread. */
struct mmd_listener {
   uint64_t value;
   void (*handler)(void *, uint64_t);
   void *context;
   struct mmd_listener *next;
};
struct NmbEvent {
   bool shared;
   uint64_t value;
   pthread_mutex_t lock;
   pthread_cond_t changed;
   struct mmd_listener *listeners;
};

/* An event wait or signal between a command buffer's passes: before pass `at` (wait) or after pass `at` - 1 (signal). */
struct mmd_event_op {
   NmbEvent *event;
   uint64_t value;
   unsigned at;
   bool signal;
   unsigned seq; /* the command buffer's order of event and blit operations */
};

#define MMD_MAX_EVENT_OPS 8

struct mmd_pass {
   struct mm_pass *pass;
   uint64_t vtc_jc, frag_jc;
   struct mmd_xr_use *xr;
   unsigned nr_xr;
};

struct NmbCommandBuffer {
   NmbQueue *queue;
   NmbCommandBuffer *qnext;
   struct mmd_pass *passes;
   unsigned nr_passes, cap_passes;
   void (*on_completed[4])(void *);
   void *on_completed_ctx[4];
   unsigned nr_on_completed;
   void (*on_scheduled[4])(void *);
   void *on_scheduled_ctx[4];
   unsigned nr_on_scheduled;
   struct mmd_event_op event_ops[MMD_MAX_EVENT_OPS];
   unsigned nr_event_ops;
   struct mmd_blit_op *blits;
   unsigned nr_blits, cap_blits, seq;
   uint64_t ticket;
   uint64_t last_seqno;
   unsigned submitted_passes;
   bool scheduled, sched_started, has_gpu_wait, submit_failed, finished;
   double gpu_start, gpu_end; /* seconds, CLOCK_MONOTONIC: the first submit and the last wait */
   /* P10b: made, committed, scheduled (before its scheduled handlers); the gap since the device's last commit with
    * passes; what the encoding thread's driver calls cost; the time a thread waited for it to be scheduled (cb->lock) */
   double t_new, t_commit, t_sched, interval, wait, sync_ms;
   struct mo_costs costs;
   uint64_t status; /* MTLCommandBufferStatus */
   char error[160];
   bool committed;
   bool released;    /* released before it finished: the completion thread destroys it after its handlers (P1) */
   bool ran_synced;  /* run on the submit thread (mo_run_synced_cb): the completion thread only finishes it */
   bool signals_after; /* P8: only event signals: a plain one, its signals set by the completion thread */
   uint64_t synced_status;
   pthread_mutex_t lock;
   pthread_cond_t done;
   NmbEncoder *open;
   NmbEncoder *free_enc; /* one cached encoder per CB so multi-pass frames avoid per-pass calloc/free */
   /* G1: the held textures its passes used, whose conversions are GPU passes: the shadow current (loaded or rendered
    * in this command buffer), a store owed at the commit */
   struct mo_conv_cbt *conv;
   unsigned nr_conv;
   struct mo_holds holds; /* what its draws took out of argument buffers */
};

/* A queue's two threads (mo_submit_thread, mo_complete_thread) run the command buffers' handlers: the scheduled ones on
 * the submit thread, the completed ones on the completion thread. A handler may release its command buffer (Core
 * Animation's completed handler drops the frontend's last reference to it, and so to its queue and device, every
 * frame), commit another, wait for one, or release the queue or the device; none of that may wait for the thread it
 * runs on. P1 (10 Dec, the first native backboardd): the completed handler's release waited for that handler to
 * return, the queue stopped, and backboardd's render thread waited for "scheduled" for good. So: a command buffer
 * released before it finished is destroyed by the completion thread once its handlers return; a queue whose last
 * reference goes on one of its own threads is freed by the last of them to leave; a device released while a queue
 * lives goes with the last queue; and a wait from a queue thread for its own queue's command buffers waits only for
 * what the other thread can still bring about (mo_wait_own), never for itself. */
enum mo_role { MO_ROLE_NONE, MO_ROLE_SUBMIT, MO_ROLE_COMPLETE };
enum { MO_SCHEDULED, MO_COMPLETED, MO_FINISHED }; /* what a wait waits for (mo_reached) */

/* What a queue thread is doing (the watchdog's report) */
enum mo_state { MO_IDLE, MO_FLOW_WAIT, MO_SUBMITTING, MO_EVENT_WAIT, MO_GPU_WAIT, MO_SCHEDULED_HANDLERS,
                MO_COMPLETED_HANDLERS, MO_WAITING_OWN };

/* -- queue.c -- */

extern _Thread_local NmbQueue *mo_tls_queue;
extern _Thread_local enum mo_role mo_tls_role;
extern _Thread_local uint64_t mo_tls_ticket;
extern const char *const mo_state_names[];
uint64_t mo_now_ns(void);
void mo_cond_wait_ns(pthread_cond_t *c, pthread_mutex_t *m, uint64_t rel_ns);
void mo_state(NmbQueue *q, enum mo_role role, enum mo_state state, uint64_t ticket);
void mo_thread_leaves(NmbQueue *q);
void mo_queue_unref(NmbQueue *q);

/* -- command_buffer.c -- */

void mo_cb_destroy(NmbCommandBuffer *cb);

/* -- sync.c -- */

void mo_sync_segment(NmbCommandBuffer *cb, struct mm_gpu *gpu, unsigned first, unsigned end, bool after);

/* -- submit.c -- */

void mo_scheduled(NmbCommandBuffer *cb);
bool mo_waits_at(const NmbCommandBuffer *cb, unsigned at);
bool mo_has_ops_at(const NmbCommandBuffer *cb, unsigned at);
bool mo_pass_has_xr_write(const struct mmd_pass *rec);
bool mo_cb_needs_sync_steps(const NmbCommandBuffer *cb);
bool mo_cb_signals_only(const NmbCommandBuffer *cb);
bool mo_pass_checks_on(void);
bool mo_submit_pass(NmbCommandBuffer *cb, struct mm_gpu *gpu, unsigned i, uint64_t *seqno);
uint64_t mo_retire_passes(NmbCommandBuffer *cb, struct mm_gpu *gpu, bool fake, unsigned first, unsigned end,
                          uint64_t last_seqno, bool has_seqno, uint64_t status, bool *hang_logged);

/* -- timing.c -- */

void mo_frame_record(NmbDevice *d, NmbCommandBuffer *cb);

/* -- wait.c -- */

void mo_wait_watched(NmbCommandBuffer *cb, int what);

/* -- event.c -- */

bool mo_event_ops(NmbCommandBuffer *cb, unsigned at);

#endif /* NM_QUEUE_H */
