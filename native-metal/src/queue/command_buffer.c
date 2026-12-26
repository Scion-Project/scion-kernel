/* SPDX-License-Identifier: MIT */
/* Command buffers: made, released, and what they are asked. */
#include "held/held.h"
#include "queue/queue.h"
#include "encode/encode.h"

NmbCommandBuffer *
mmd_command_buffer_new(NmbQueue *q)
{
   NmbCommandBuffer *cb = calloc(1, sizeof(*cb));
   if (!cb) {
      MMD_REFUSE(MM_DRIVER ": out of memory");
      return NULL;
   }
   pthread_mutex_lock(&q->lock);
   q->refs++;
   pthread_mutex_unlock(&q->lock);
   cb->queue = q;
   cb->t_new = mo_now();
   memset(&mo_tls_costs, 0, sizeof(mo_tls_costs)); /* (what this thread's calls cost from here to the commit) */
   pthread_mutex_init(&cb->lock, NULL);
   pthread_cond_init(&cb->done, NULL);
   return cb;
}

void
mo_cb_destroy(NmbCommandBuffer *cb)
{
   if (cb->open)
      mmd_encoder_discard(cb->open);
   /* a command buffer that completed (status 4: every job done, none faulted or timed out) or was never committed gives
    * its passes' buffers to the device's cache; one that errored gives them back to the kernel */
   const bool gpu_done = cb->status == 4 || cb->status < 2;
   for (unsigned i = 0; i < cb->nr_passes; i++) {
      mm_pass_destroy_done(cb->passes[i].pass, gpu_done);
      mo_xr_uses_release(cb->passes[i].xr, cb->passes[i].nr_xr);
   }
   mo_holds_end(&cb->holds);
   free(cb->passes);
   free(cb->blits);
   free(cb->conv);
   mo_encoder_destroy(cb->free_enc);
   pthread_mutex_destroy(&cb->lock);
   pthread_cond_destroy(&cb->done);
   NmbQueue *q = cb->queue;
   free(cb);
   mo_queue_unref(q);
}

/* A command buffer still running is not freed under the GPU. Released on a queue thread (a handler: its own, or
 * another command buffer's), it is marked and the completion thread destroys it once its completed handlers have
 * returned: that thread may be this one. From any other thread the release waits for it to finish, as it always has
 * (the frontend's last reference goes after its completed handler has returned, so that is the time the handler takes
 * to return), so it is gone when the release returns; that wait is watched (mo_wait_watched). */
void
mmd_command_buffer_release(NmbCommandBuffer *cb)
{
   if (!cb)
      return;
   if (cb->committed) {
      if (!mo_tls_queue)
         mo_wait_watched(cb, MO_FINISHED);
      pthread_mutex_lock(&cb->lock);
      while (!cb->finished && (mm_queue_mutation & MM_QM_RELEASE_WAITS)) /* the twin: before P1's fix */
         pthread_cond_wait(&cb->done, &cb->lock);
      const bool later = !cb->finished;
      cb->released = later;
      pthread_mutex_unlock(&cb->lock);
      if (later)
         return;
   }
   mo_cb_destroy(cb);
}

bool
mmd_command_buffer_on_completed(NmbCommandBuffer *cb, void (*handler)(void *context), void *context)
{
   if (cb->committed || cb->nr_on_completed == 4) {
      MMD_REFUSE(MM_DRIVER ": a completion handler after commit (or a fifth one)");
      return false;
   }
   cb->on_completed[cb->nr_on_completed] = handler;
   cb->on_completed_ctx[cb->nr_on_completed++] = context;
   return true;
}

bool
mmd_command_buffer_on_scheduled(NmbCommandBuffer *cb, void (*handler)(void *context), void *context)
{
   if (cb->committed || cb->nr_on_scheduled == 4) {
      MMD_REFUSE(MM_DRIVER ": a scheduled handler after commit (or a fifth one)");
      return false;
   }
   cb->on_scheduled[cb->nr_on_scheduled] = handler;
   cb->on_scheduled_ctx[cb->nr_on_scheduled++] = context;
   return true;
}

double
mmd_command_buffer_gpu_time(const NmbCommandBuffer *cb, bool end)
{
   return cb->status >= 4 ? (end ? cb->gpu_end : cb->gpu_start) : 0;
}

/* Whether a resource's storage is in this command buffer's work: 0 once it completed, else "unknown" (the frontend
 * then waits, as it would for any pending command buffer). */
int
mmd_command_buffer_uses_buffer(const NmbCommandBuffer *cb, const NmbBuffer *b)
{
   (void)b;
   return cb->status >= 4 ? 0 : -1;
}

int
mmd_command_buffer_uses_texture(const NmbCommandBuffer *cb, const NmbTexture *t)
{
   (void)t;
   return cb->status >= 4 ? 0 : -1;
}

uint64_t
mmd_command_buffer_status(const NmbCommandBuffer *cb)
{
   NmbCommandBuffer *m = (NmbCommandBuffer *)cb;
   pthread_mutex_lock(&m->lock);
   uint64_t s = m->status;
   pthread_mutex_unlock(&m->lock);
   return s;
}

size_t
mmd_command_buffer_error(const NmbCommandBuffer *cb, char *out, size_t size)
{
   const size_t n = strlen(cb->error);
   if (out && size) {
      strncpy(out, cb->error, size - 1);
      out[size - 1] = 0;
   }
   return n;
}

unsigned
mm_objects_command_buffer_passes(const struct NmbCommandBuffer *cb, bool *ran_synced)
{
   if (ran_synced)
      *ran_synced = cb->ran_synced;
   return cb->nr_passes;
}
