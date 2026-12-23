/* SPDX-License-Identifier: MIT */
/* Compute pipelines. */
#include "device/device.h"
#include "pipeline/pipeline.h"

#define MO_EXECUTION_WIDTH 4 /* a Bifrost v6 warp (pan_subgroup_size(6)) */

static NmbComputePipeline *
mo_compute_pipeline(NmbDevice *d, NmbFunction *fn, uint64_t max_threads)
{
   if (!fn || !fn->air || mm_air_function_type(fn->air) != 3) {
      MO_REFUSE("compute_pipeline_new", "mali-metal: %s",
                !fn ? "a compute pipeline without a function"
                    : "not supported: a compute pipeline of a function that is not a kernel");
      return NULL;
   }
   NmbComputePipeline *cp = calloc(1, sizeof(*cp));
   if (!cp) {
      MO_REFUSE("compute_pipeline_new", "mali-metal: out of memory");
      return NULL;
   }
   mm_set_call("compute_pipeline_new");
   cp->textures_3d = mo_textures_3d(fn->air);
   cp->textures_cube = mo_textures_cube(fn->air);
   if (!(cp->k = mm_kernel_new(d->dev, fn->air)) || !mo_samplers_make(d, "compute_pipeline_new", fn->air, &cp->samplers)) {
      mo_samplers_free(&cp->samplers);
      mm_kernel_destroy(cp->k);
      free(cp);
      return NULL;
   }
   mm_set_call(NULL);
   cp->device = d;
   cp->max_threads = max_threads && max_threads < MO_THREADS_PER_GROUP ? max_threads : MO_THREADS_PER_GROUP;
   return cp;
}

NmbComputePipeline *
mmd_compute_pipeline_new(NmbDevice *d, NmbFunction *fn)
{
   const double t0 = mo_now();
   NmbComputePipeline *cp = mo_compute_pipeline(d, fn, 0);
   mo_count_pipeline(d, t0, cp != NULL);
   return cp;
}

NmbComputePipeline *
mmd_compute_pipeline_new_with_options(NmbDevice *d, NmbFunction *fn, const struct NmbPipelineOptions *options)
{
   if (!mo_archive_lookup_only(options))
      return mmd_compute_pipeline_new(d, fn);
   mm_set_cache_only(true);
   NmbComputePipeline *cp = mmd_compute_pipeline_new(d, fn);
   const bool missed = mm_cache_only_missed();
   mm_set_cache_only(false);
   if (!cp && missed)
      mo_archive_missed("compute_pipeline_new_with_options", options);
   return cp;
}

/* MTLComputePipelineDescriptor: maxTotalThreadsPerThreadgroup lowers the pipeline's maximum;
 * threadGroupSizeIsMultipleOfThreadExecutionWidth and the buffers' mutability are hints. */
NmbComputePipeline *
mmd_compute_pipeline_new_with_descriptor(NmbDevice *d, const struct NmbComputePipelineDescriptor *desc,
                                         const struct NmbPipelineOptions *options)
{
   if (!desc) {
      MMD_REFUSE("mali-metal: a compute pipeline without a descriptor");
      return NULL;
   }
   if (desc->linked.function_count || desc->indirect || desc->adding_binary_functions) {
      MO_REFUSE("compute_pipeline_new_with_descriptor", "mali-metal: not supported: this compute pipeline (%s)",
                desc->indirect ? "indirect command buffers" : "linked or binary functions");
      return NULL;
   }
   const bool lookup = mo_archive_lookup_only(options);
   if (lookup)
      mm_set_cache_only(true);
   const double t0 = mo_now();
   NmbComputePipeline *cp = mo_compute_pipeline(d, desc->function, desc->max_threads);
   mo_count_pipeline(d, t0, cp != NULL);
   if (lookup) {
      const bool missed = mm_cache_only_missed();
      mm_set_cache_only(false);
      if (!cp && missed)
         mo_archive_missed("compute_pipeline_new_with_descriptor", options);
   }
   return cp;
}

void
mmd_compute_pipeline_release(NmbComputePipeline *cp)
{
   if (!cp)
      return;
   mm_kernel_destroy(cp->k);
   mo_samplers_free(&cp->samplers);
   free(cp);
}

uint64_t
mmd_compute_pipeline_max_threads(const NmbComputePipeline *cp)
{
   return cp ? cp->max_threads : 0;
}

uint64_t
mmd_compute_pipeline_execution_width(const NmbComputePipeline *cp)
{
   return cp ? MO_EXECUTION_WIDTH : 0;
}

uint64_t
mmd_compute_pipeline_static_threadgroup_memory(const NmbComputePipeline *cp)
{
   struct mm_kernel_props p;
   if (!cp)
      return 0;
   mm_kernel_get_props(cp->k, &p);
   return p.static_threadgroup_bytes;
}

/* requiredThreadsPerThreadgroup: none (0, 0, 0), as Metal answers for a kernel that sets none. */
bool
mmd_compute_pipeline_required_threads(const NmbComputePipeline *cp, uint64_t out[3])
{
   if (!cp || !out) {
      MMD_REFUSE("mali-metal: requiredThreadsPerThreadgroup without a pipeline or an answer");
      return false;
   }
   out[0] = out[1] = out[2] = 0;
   return true;
}
