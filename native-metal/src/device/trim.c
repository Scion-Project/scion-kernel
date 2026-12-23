/* SPDX-License-Identifier: MIT */
/* When the caches are given back: after a while without a commit, on memory pressure and in the background. */
#include "device/device.h"

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#endif

void
mm_objects_idle_heap(NmbDevice *d, bool on)
{
   pthread_mutex_lock(&d->trim_lock);
   d->idle_heap = on;
   pthread_mutex_unlock(&d->trim_lock);
}

/* The process entered the background (an app or an extension: it is about to be suspended, and a suspended process's
 * GPU memory stays wired). With MM_IDLE_HEAP=1 both caches and the tiler heap are given back; the bytes. */
uint64_t
mm_objects_background(NmbDevice *d)
{
   pthread_mutex_lock(&d->trim_lock);
   const bool on = d->idle_heap;
   if (on)
      d->backgrounds++;
   pthread_mutex_unlock(&d->trim_lock);
   return on ? mm_objects_trim(d, "the process entered the background") : 0;
}

uint64_t
mm_objects_backgrounds(NmbDevice *d)
{
   pthread_mutex_lock(&d->trim_lock);
   const uint64_t n = d->backgrounds;
   pthread_mutex_unlock(&d->trim_lock);
   return n;
}

void
mm_objects_idle_keep(NmbDevice *d, uint64_t pass_bytes, uint64_t resource_bytes)
{
   pthread_mutex_lock(&d->trim_lock);
   d->idle_keep_pass = pass_bytes;
   d->idle_keep_res = resource_bytes;
   pthread_mutex_unlock(&d->trim_lock);
}

void
mm_objects_idle_deep(NmbDevice *d, unsigned ms, uint64_t pass_bytes, uint64_t resource_bytes)
{
   pthread_mutex_lock(&d->trim_lock);
   d->idle_deep_ms = ms;
   d->deep_keep_pass = pass_bytes;
   d->deep_keep_res = resource_bytes;
   pthread_cond_broadcast(&d->trim_cond);
   pthread_mutex_unlock(&d->trim_lock);
}

uint64_t
mm_objects_trims_deep(NmbDevice *d)
{
   pthread_mutex_lock(&d->trim_lock);
   const uint64_t n = d->trims_deep;
   pthread_mutex_unlock(&d->trim_lock);
   return n;
}

void
mm_objects_idle_trim_ms(NmbDevice *d, unsigned ms)
{
   pthread_mutex_lock(&d->trim_lock);
   d->idle_trim_ms = ms;
   pthread_cond_broadcast(&d->trim_cond);
   pthread_mutex_unlock(&d->trim_lock);
}

void
mm_objects_trim_stats(NmbDevice *d, uint64_t *idle, uint64_t *pressure, uint64_t *bytes)
{
   pthread_mutex_lock(&d->trim_lock);
   if (idle)
      *idle = d->trims_idle;
   if (pressure)
      *pressure = d->trims_pressure;
   if (bytes)
      *bytes = d->trimmed_bytes;
   pthread_mutex_unlock(&d->trim_lock);
}

static void *
mo_trim_thread(void *arg)
{
   NmbDevice *d = arg;
   pthread_mutex_lock(&d->trim_lock);
   while (!d->trim_stop) {
      const unsigned ms = d->idle_trim_ms;
      const double idle = mo_now() - d->last_commit;
      const unsigned deep_ms = d->idle_deep_ms;
      if (ms && d->trim_stage == 0 && idle * 1000.0 >= ms) {
         d->trim_stage = 1;
         d->trims_idle++;
         /* P8: the working set of the next wake stays (a close after an app sat still made its 100 to 300 pass and
          * texture buffers again); memory pressure still gives back all. P9: the resource cache's floor is the
          * cache (a close's snapshot and backdrop textures, 31 MiB on the phone); the deep trim takes it down.
          * mm_idle_keep_mutation 1: nothing kept (P3's); 2: the deep floors at once (P8's). */
         const bool keep = mm_idle_keep_mutation != 1, deep = mm_idle_keep_mutation == 2;
         const uint64_t kp = !keep ? 0 : deep ? d->deep_keep_pass : d->idle_keep_pass;
         const uint64_t kr = !keep ? 0 : deep ? d->deep_keep_res : d->idle_keep_res;
         pthread_mutex_unlock(&d->trim_lock);
         char why[64];
         snprintf(why, sizeof(why), "no commit for %u ms", ms);
         mo_trim_keep(d, why, kp, kr);
         pthread_mutex_lock(&d->trim_lock);
         continue;
      }
      if (ms && deep_ms && d->trim_stage == 1 && idle * 1000.0 >= deep_ms) {
         d->trim_stage = 2;
         d->trims_deep++;
         const uint64_t kp = d->deep_keep_pass, kr = d->deep_keep_res;
         pthread_mutex_unlock(&d->trim_lock);
         char why[64];
         snprintf(why, sizeof(why), "no commit for %u ms, deep", deep_ms);
         mo_trim_keep(d, why, kp, kr);
         mo_heap_give_back(d, why);
         pthread_mutex_lock(&d->trim_lock);
         continue;
      }
      /* wake at the next deadline, or in a second when none is left or off (a commit or a new period wakes it) */
      double wait_s = !ms                                       ? 1.0
                      : d->trim_stage == 0                      ? (double)ms / 1000.0 - idle
                      : d->trim_stage == 1 && deep_ms           ? (double)deep_ms / 1000.0 - idle
                                                                : 1.0;
      if (wait_s < 0.001)
         wait_s = 0.001;
      struct timespec ts;
      clock_gettime(CLOCK_REALTIME, &ts);
      const long long ns = (long long)ts.tv_nsec + (long long)(wait_s * 1e9);
      ts.tv_sec += (time_t)(ns / 1000000000ll);
      ts.tv_nsec = (long)(ns % 1000000000ll);
      pthread_cond_timedwait(&d->trim_cond, &d->trim_lock, &ts);
   }
   pthread_mutex_unlock(&d->trim_lock);
   return NULL;
}

#if defined(__APPLE__)
static void
mo_pressure_event(void *ctx)
{
   NmbDevice *d = ctx;
   const unsigned long level = d->pressure ? dispatch_source_get_data(d->pressure) : 0;
   pthread_mutex_lock(&d->trim_lock);
   d->trims_pressure++;
   pthread_mutex_unlock(&d->trim_lock);
   mm_objects_trim(d, level & DISPATCH_MEMORYPRESSURE_CRITICAL ? "memory pressure: critical" : "memory pressure: warn");
}

static void
mo_pressure_noop(void *ctx)
{
   (void)ctx;
}

/* UIKit's "did enter background" for an app, Foundation's for an extension: posted in this process, by name (no UIKit
 * here). backboardd and SpringBoard never get one. */
static void
mo_background_event(CFNotificationCenterRef center, void *observer, CFNotificationName name, const void *object,
                    CFDictionaryRef info)
{
   (void)center;
   (void)name;
   (void)object;
   (void)info;
   mm_objects_background(observer);
}
#endif

/* At a commit: the time, and the trim thread (and the memory-pressure source) started the first time. */
void
mo_trim_commit(NmbDevice *d)
{
   pthread_mutex_lock(&d->trim_lock);
   d->last_commit = mo_now();
   const bool was_trimmed = d->trim_stage != 0;
   d->trim_stage = 0;
   const bool start = !d->trim_started;
   d->trim_started = true;
   if (start && pthread_create(&d->trim_thread, NULL, mo_trim_thread, d) != 0)
      d->trim_started = false;
   if (was_trimmed)
      pthread_cond_broadcast(&d->trim_cond);
   pthread_mutex_unlock(&d->trim_lock);
#if defined(__APPLE__)
   if (start && !d->gpu->simulated) {
      d->pressure_q = dispatch_queue_create(MM_DRIVER ".memory-pressure", DISPATCH_QUEUE_SERIAL);
      d->pressure = d->pressure_q ? dispatch_source_create(DISPATCH_SOURCE_TYPE_MEMORYPRESSURE, 0,
                                                           DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL,
                                                           d->pressure_q)
                                  : NULL;
      if (d->pressure) {
         dispatch_set_context(d->pressure, d);
         dispatch_source_set_event_handler_f(d->pressure, mo_pressure_event);
         dispatch_resume(d->pressure);
      }
      if (d->idle_heap) {
         CFNotificationCenterRef nc = CFNotificationCenterGetLocalCenter();
         CFNotificationCenterAddObserver(nc, d, mo_background_event, CFSTR("UIApplicationDidEnterBackgroundNotification"),
                                         NULL, CFNotificationSuspensionBehaviorDeliverImmediately);
         CFNotificationCenterAddObserver(nc, d, mo_background_event, CFSTR("NSExtensionHostDidEnterBackgroundNotification"),
                                         NULL, CFNotificationSuspensionBehaviorDeliverImmediately);
         d->background_observed = true;
      }
   }
#endif
}

void
mo_trim_stop(NmbDevice *d)
{
#if defined(__APPLE__)
   if (d->background_observed) {
      CFNotificationCenterRemoveEveryObserver(CFNotificationCenterGetLocalCenter(), d);
      d->background_observed = false;
   }
   if (d->pressure) {
      dispatch_source_cancel(d->pressure);
      dispatch_sync_f(d->pressure_q, NULL, mo_pressure_noop); /* a handler running now has returned */
      dispatch_release(d->pressure);
      d->pressure = NULL;
   }
   if (d->pressure_q) {
      dispatch_release(d->pressure_q);
      d->pressure_q = NULL;
   }
#endif
   pthread_mutex_lock(&d->trim_lock);
   const bool started = d->trim_started;
   d->trim_stop = true;
   pthread_cond_broadcast(&d->trim_cond);
   pthread_mutex_unlock(&d->trim_lock);
   if (started)
      pthread_join(d->trim_thread, NULL);
}
