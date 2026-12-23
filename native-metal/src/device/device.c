/* SPDX-License-Identifier: MIT */
/* The device: opened over a GPU, released, and what the tests ask it for. */
#include "device/device.h"
#include "held/held.h"
#include "blit/blit.h"

const char *
mmd_last_error(void)
{
   return mm_last_error();
}

static void
mo_gpu_close(NmbDevice *d)
{
   if (d->fake)
      mm_fake_gpu_destroy(d->fake);
   else
      mm_drm_gpu_close(d->gpu);
}

/* loader: "fake" opens the host tests' fake GPU; NULL, "panfrost" or "starbite" the phone's (src/drm_gpu.c: Panfrost's
 * DRM requests through starbite-drm to StarbiteMali). */
NmbDevice *
mmd_device_open(const char *loader, const char *cache)
{
   const bool fake = loader && strcmp(loader, "fake") == 0;
   if (!fake && loader && strcmp(loader, "panfrost") != 0 && strcmp(loader, "starbite") != 0) {
      MMD_REFUSE("mali-metal: not supported: a GPU backend for \"%s\" (fake, panfrost or starbite)", loader);
      return NULL;
   }
   NmbDevice *d = calloc(1, sizeof(*d));
   if (!d) {
      MMD_REFUSE("mali-metal: out of memory");
      return NULL;
   }
   if (fake) {
      if (!(d->fake = mm_fake_gpu_new())) {
         free(d);
         MMD_REFUSE("mali-metal: out of memory");
         return NULL;
      }
      d->gpu = &d->fake->gpu;
   } else if (!(d->gpu = mm_drm_gpu_open())) {
      free(d);
      return NULL;
   }
   if (!(d->dev = mm_device_new(d->gpu))) {
      mo_gpu_close(d);
      free(d);
      return NULL;
   }
   mm_device_set_cache(d->dev, cache);
   d->perf_t0 = mo_now();
   pthread_mutex_init(&d->stats_lock, NULL);
   pthread_mutex_init(&d->imports_lock, NULL);
   pthread_mutex_init(&d->life_lock, NULL);
   pthread_mutex_init(&d->res_cache.lock, NULL);
   d->res_cache.limit = MM_RES_CACHE_LIMIT_DEFAULT;
   pthread_mutex_init(&d->trim_lock, NULL);
   pthread_cond_init(&d->trim_cond, NULL);
   {
      const char *e = getenv("MM_IDLE_TRIM_MS");
      d->idle_trim_ms = e ? (unsigned)strtoul(e, NULL, 10) : 3000;
      /* P8: MM_IDLE_KEEP_KIB=pass,resource; P9: MM_IDLE_DEEP_MS and MM_IDLE_DEEP_KEEP_KIB=pass,resource (defaults in
       * mali_metal.h) */
      d->idle_keep_pass = MM_IDLE_KEEP_PASS_DEFAULT;
      d->idle_keep_res = MM_IDLE_KEEP_RES_DEFAULT;
      d->deep_keep_pass = MM_IDLE_DEEP_KEEP_PASS_DEFAULT;
      d->deep_keep_res = MM_IDLE_DEEP_KEEP_RES_DEFAULT;
      const char *ih = getenv("MM_IDLE_HEAP");
      d->idle_heap = ih && strtoul(ih, NULL, 10) == 1;
      const char *dm = getenv("MM_IDLE_DEEP_MS");
      d->idle_deep_ms = dm ? (unsigned)strtoul(dm, NULL, 10) : MM_IDLE_DEEP_MS_DEFAULT;
      const char *dk = getenv("MM_IDLE_DEEP_KEEP_KIB");
      if (dk) {
         char *end = NULL;
         d->deep_keep_pass = (uint64_t)strtoull(dk, &end, 10) << 10;
         if (end && *end == ',')
            d->deep_keep_res = (uint64_t)strtoull(end + 1, NULL, 10) << 10;
      }
      const char *k = getenv("MM_IDLE_KEEP_KIB");
      if (k) {
         char *end = NULL;
         d->idle_keep_pass = (uint64_t)strtoull(k, &end, 10) << 10;
         if (end && *end == ',')
            d->idle_keep_res = (uint64_t)strtoull(end + 1, NULL, 10) << 10;
      }
   }
   /* imported memory synced per pass, the ranges it names (mo_sync), not every imported buffer at every submit */
   d->gpu->sync_by_caller = d->gpu->ops->sync != NULL;
   return d;
}

struct mm_fake_gpu *
mm_objects_fake_gpu(struct NmbDevice *d)
{
   return d ? d->fake : NULL;
}

struct mm_pipeline *
mm_objects_pipeline(struct NmbRenderPipeline *rp)
{
   return rp ? rp->p : NULL;
}

void
mm_objects_shader_stats(NmbDevice *d, unsigned *compiled, unsigned *hits, unsigned *stores)
{
   mm_device_shader_stats(d->dev, compiled, hits, stores);
}

struct mm_device *
mm_objects_mm_device(NmbDevice *d)
{
   return d->dev;
}

struct mm_gpu *
mm_objects_gpu(struct NmbDevice *d)
{
   return d ? d->gpu : NULL;
}

static void
mo_device_destroy(NmbDevice *d)
{
   mo_trim_stop(d);
   mo_gpu_blit_destroy(d);
   mmd_texture_release(d->null_texture);
   mmd_texture_release(d->null_texture_3d);
   mmd_texture_release(d->null_texture_cube);
   mo_conv_dev_destroy(d);
   mo_res_cache_finish(d);
   mm_device_destroy(d->dev);
   mo_gpu_close(d);
   pthread_mutex_destroy(&d->stats_lock);
   pthread_mutex_destroy(&d->imports_lock);
   pthread_mutex_destroy(&d->life_lock);
   pthread_mutex_destroy(&d->trim_lock);
   pthread_cond_destroy(&d->trim_cond);
   free(d->ft);
   free(d);
}

void
mmd_device_release(NmbDevice *d)
{
   if (!d)
      return;
   pthread_mutex_lock(&d->life_lock);
   const bool later = d->live_queues > 0;
   d->release_pending = later;
   pthread_mutex_unlock(&d->life_lock);
   if (!later)
      mo_device_destroy(d);
}

/* A queue of the device is gone: a device released before it goes now. */
void
mo_device_queue_gone(NmbDevice *d)
{
   pthread_mutex_lock(&d->life_lock);
   const bool last = --d->live_queues == 0 && d->release_pending;
   pthread_mutex_unlock(&d->life_lock);
   if (last)
      mo_device_destroy(d);
}

size_t
mmd_device_name(const NmbDevice *d, char *out, size_t size)
{
   static const char name[] = "Mali-G72 MP18 (mali-metal)";
   (void)d;
   if (out && size) {
      strncpy(out, name, size - 1);
      out[size - 1] = 0;
   }
   return sizeof(name) - 1;
}

/* mali-metal keeps no runtime messages: its refusals reach the frontend's hook, its errors nmb_last_error. */
size_t
mmd_last_warning(char *out, size_t size)
{
   if (out && size)
      out[0] = 0;
   return 0;
}

size_t
mmd_take_message(char *out, size_t size)
{
   if (out && size)
      out[0] = 0;
   return 0;
}
