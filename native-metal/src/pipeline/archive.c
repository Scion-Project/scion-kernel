/* SPDX-License-Identifier: MIT */
/* Binary archives: the shader cache under Metal's name for it. */
#include "objects.h"

/* A binary archive here keeps no binaries: mali-metal's shader cache (the device's cache directory) keeps every
 * compiled function, keyed by its AIR and constants, whether or not an archive named it. Adding a pipeline makes it
 * (so its shaders are compiled and cached, as Metal's add does) and counts it; serializing writes a short text file
 * saying so; an archive opened from a file takes any file (another driver's archive included) as an empty archive. */
struct NmbBinaryArchive {
   NmbDevice *device;
   uint64_t render, compute;
};

NmbBinaryArchive *
mmd_binary_archive_new(NmbDevice *d, const char *path)
{
   if (path) {
      FILE *f = fopen(path, "rb");
      if (!f) {
         MMD_REFUSE("mali-metal: binary archive %s cannot be opened", path);
         return NULL;
      }
      fclose(f);
   }
   NmbBinaryArchive *a = calloc(1, sizeof(*a));
   if (!a) {
      MMD_REFUSE("mali-metal: out of memory");
      return NULL;
   }
   a->device = d;
   return a;
}

void
mmd_binary_archive_release(NmbBinaryArchive *a)
{
   free(a);
}

bool
mmd_binary_archive_add_render(NmbBinaryArchive *a, const struct NmbRenderPipelineDescriptor *desc)
{
   NmbRenderPipeline *rp = mmd_render_pipeline_new(a->device, desc);
   if (!rp)
      return false; /* its refusal or failure, by the pipeline's name */
   mmd_render_pipeline_release(rp);
   a->render++;
   return true;
}

bool
mmd_binary_archive_serialize(NmbBinaryArchive *a, const char *path)
{
   FILE *f = path ? fopen(path, "w") : NULL;
   if (!f) {
      MMD_REFUSE("mali-metal: binary archive %s cannot be written", path ? path : "(no path)");
      return false;
   }
   fprintf(f, "mali-metal binary archive: %llu render and %llu compute pipelines were added; the binaries are in "
           "mali-metal's shader cache, not here\n", (unsigned long long)a->render, (unsigned long long)a->compute);
   const bool ok = fclose(f) == 0;
   if (!ok)
      MMD_REFUSE("mali-metal: binary archive %s cannot be written", path);
   return ok;
}

bool
mmd_binary_archive_add_compute(NmbBinaryArchive *a, NmbFunction *fn)
{
   NmbComputePipeline *cp = mmd_compute_pipeline_new(a->device, fn);
   if (!cp)
      return false;
   mmd_compute_pipeline_release(cp);
   a->compute++;
   return true;
}

bool
mmd_binary_archive_add_compute_descriptor(NmbBinaryArchive *a, const struct NmbComputePipelineDescriptor *desc)
{
   NmbComputePipeline *cp = mmd_compute_pipeline_new_with_descriptor(a->device, desc, NULL);
   if (!cp)
      return false;
   mmd_compute_pipeline_release(cp);
   a->compute++;
   return true;
}
