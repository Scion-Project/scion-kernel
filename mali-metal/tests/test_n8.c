/* SPDX-License-Identifier: MIT */
/*
 * What the desk found reading the present path for N8 (backboardd's first frames on mali-metal), with twins:
 *
 *   - Core Animation's server commits a frame with commitAndWaitUntilSubmitted (the frontend: a commit, then a wait
 *     until scheduled) and then names the frame's surface in its swap; the kernel's present waits for the chains in
 *     its queue when the swap came (docs/ios27/PRESENT.md). mali-metal said "scheduled" before it submitted anything,
 *     so a swap could name a surface none of whose passes the kernel had. Scheduled now comes once the last pass is
 *     submitted, and earlier only before an event wait (the CPU may set the event once it is scheduled: test_sync).
 */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mm_private.h"
#include "mm_test.h"
#include "mmd_abi.h"

static struct mm_fake_gpu *sched_gpu;
static unsigned sched_submits[4], nr_sched;

static void
on_sched(void *ctx)
{
   (void)ctx;
   if (nr_sched < 4)
      sched_submits[nr_sched] = sched_gpu->nr_submits, __atomic_store_n(&nr_sched, nr_sched + 1, __ATOMIC_RELEASE);
}

static bool
clear_pass(NmbCommandBuffer *cb, NmbTexture *target)
{
   struct NmbRenderPassDescriptor pass = {0};
   pass.colors[0] = (struct NmbPassAttachment){.texture = target, .load = 2, .store = 1};
   pass.width = pass.height = 64;
   NmbEncoder *e = mmd_render_encoder_new(cb, &pass);
   return e && mmd_encoder_end(e);
}

static void
test_scheduled_after_submit(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   sched_gpu = mm_objects_fake_gpu(dev);
   NmbQueue *q = mmd_queue_new(dev);
   struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = 64, .height = 64, .levels = 1, .samples = 1};
   NmbTexture *t = mmd_texture_new(dev, &td);
   NmbEvent *ev = mmd_event_new(dev, true);
   /* 0: a frame of three passes, as commitAndWaitUntilSubmitted commits it; 1, the twin: a wait for an event between
    * pass 0 and pass 1, which the CPU sets only once the command buffer is scheduled */
   for (unsigned run = 0; run < 2 && t && ev; run++) {
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      nr_sched = 0;
      const unsigned before = sched_gpu->nr_submits;
      bool ok = clear_pass(cb, t) && (!run || mmd_command_buffer_wait_event(cb, ev, 1)) && clear_pass(cb, t) &&
                clear_pass(cb, t) && mmd_command_buffer_on_scheduled(cb, on_sched, NULL) &&
                mmd_command_buffer_commit(cb) && mmd_command_buffer_wait_scheduled(cb);
      CHECK(ok, "%s: committed and scheduled: %s", run ? "twin" : "frame", mmd_last_error());
      /* the handler runs on the completion thread just after the waiter is woken */
      for (int i = 0; i < 200 && ok && !__atomic_load_n(&nr_sched, __ATOMIC_ACQUIRE); i++)
         nanosleep(&(struct timespec){0, 5000000}, NULL);
      if (!run)
         CHECK(nr_sched == 1 && sched_submits[0] == before + 3,
               "scheduled once all 3 passes were in the kernel's queue (%u of them; before M4: 0)",
               nr_sched ? sched_submits[0] - before : 0);
      else {
         CHECK(nr_sched == 1 && sched_submits[0] == before + 1,
               "twin: scheduled before the event wait, after pass 0 (%u submitted), so the CPU can set the event",
               nr_sched ? sched_submits[0] - before : 0);
         CHECK(mmd_shared_event_set_value(ev, 1), "the CPU sets the event");
      }
      CHECK(mmd_command_buffer_wait(cb, 1000) == 0 && mmd_command_buffer_status(cb) == 4 &&
               sched_gpu->nr_submits == before + 3,
            "%s: completes, 3 passes submitted", run ? "twin" : "frame");
      mmd_command_buffer_release(cb);
   }
   mmd_event_release(ev);
   mmd_texture_release(t);
   mmd_queue_release(q);
   mmd_device_release(dev);
}

void
mm_test_n8(void)
{
   test_scheduled_after_submit();
}
