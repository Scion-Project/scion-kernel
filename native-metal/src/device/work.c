/* SPDX-License-Identifier: MIT */
/* How many pipelines were made, how long that took, and what the shader cache did. */
#include "device/device.h"

/* A render or compute pipeline made (or not) since t0, for nmb_device_work_stats. */
void
mo_count_pipeline(NmbDevice *d, double t0, bool made)
{
   const uint64_t us = (uint64_t)((mo_now() - t0) * 1e6);
   mo_tls_costs.compile += (double)us / 1e3;
   mo_tls_costs.compiles++;
   pthread_mutex_lock(&d->stats_lock);
   d->pipelines++;
   d->pipeline_us += us;
   if (us > d->pipeline_max_us)
      d->pipeline_max_us = us;
   d->pipelines_failed += !made;
   pthread_mutex_unlock(&d->stats_lock);
}

/* The bridge's ten words: pipeline makings (count, total us, longest us, waited us, failed), runtime messages (info,
 * warning+: mali-metal keeps none), shader cache hits / misses (AIR compiles) / writes. */
bool
mmd_device_work_stats(const NmbDevice *d, uint64_t out[10])
{
   if (!d || !out) {
      MMD_REFUSE("mali-metal: work stats of no device");
      return false;
   }
   unsigned compiled = 0, hits = 0, stores = 0;
   mm_device_shader_stats(d->dev, &compiled, &hits, &stores);
   pthread_mutex_lock((pthread_mutex_t *)&d->stats_lock);
   out[0] = d->pipelines;
   out[1] = d->pipeline_us;
   out[2] = d->pipeline_max_us;
   out[3] = 0; /* pipelines are made on the caller's thread: nobody waits for another's */
   out[4] = d->pipelines_failed;
   pthread_mutex_unlock((pthread_mutex_t *)&d->stats_lock);
   out[5] = out[6] = 0;
   out[7] = hits;
   out[8] = compiled;
   out[9] = stores;
   return true;
}

bool
mmd_device_shader_cache_stats(const NmbDevice *d, struct NmbShaderCacheStats *out)
{
   if (!d || !out) {
      MMD_REFUSE("mali-metal: shader cache stats of no device");
      return false;
   }
   unsigned compiled = 0, hits = 0, stores = 0;
   mm_device_shader_stats(d->dev, &compiled, &hits, &stores);
   memset(out, 0, sizeof(*out));
   out->hits = hits;
   out->misses = compiled;
   out->writes = stores;
   return true;
}

size_t
mmd_device_work_counts_text(const NmbDevice *d, char *out, size_t size)
{
   uint64_t w[10];
   if (!mmd_device_work_stats(d, w))
      return 0;
   char text[160];
   const int n = snprintf(text, sizeof(text), "mali-metal pipelines %llu (%llu failed), shader compiles %llu, cache hits "
                          "%llu, stores %llu", (unsigned long long)w[0], (unsigned long long)w[4],
                          (unsigned long long)w[8], (unsigned long long)w[7], (unsigned long long)w[9]);
   if (out && size) {
      strncpy(out, text, size - 1);
      out[size - 1] = 0;
   }
   return n > 0 ? (size_t)n : 0;
}
