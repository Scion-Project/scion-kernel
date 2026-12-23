/* SPDX-License-Identifier: MIT */
/* Which GPU a device is opened over (native-metal/include/mm_gpu.h): the phone's, or the host tests' fake one. */
#include <string.h>

#include "mali_metal.h"

/* loader: "fake" opens the host tests' fake GPU; NULL, "panfrost" or "starbite" the phone's (src/drm_gpu.c: Panfrost's
 * DRM requests through starbite-drm to StarbiteMali). */
struct mm_gpu *
mm_gpu_open(const char *loader)
{
   if (loader && strcmp(loader, "fake") == 0) {
      struct mm_fake_gpu *f = mm_fake_gpu_new();
      if (!f) {
         mm_set_call("device_open");
         mm_set_error(MM_DRIVER ": out of memory");
      }
      return f ? &f->gpu : NULL;
   }
   if (loader && strcmp(loader, "panfrost") != 0 && strcmp(loader, "starbite") != 0) {
      mm_set_call("device_open");
      mm_set_error(MM_DRIVER ": not supported: a GPU backend for \"%s\" (fake, panfrost or starbite)", loader);
      return NULL;
   }
   return mm_drm_gpu_open();
}

void
mm_gpu_close(struct mm_gpu *gpu)
{
   if (gpu->simulated)
      mm_fake_gpu_destroy(gpu->impl);
   else
      mm_drm_gpu_close(gpu);
}

struct mm_fake_gpu *
mm_objects_fake_gpu(struct NmbDevice *d)
{
   struct mm_gpu *gpu = mm_objects_gpu(d);
   return gpu && gpu->simulated ? gpu->impl : NULL;
}
