/* SPDX-License-Identifier: MIT */
/* Compute encoders and their dispatches. */
#include "pipeline/pipeline.h"
#include "queue/queue.h"
#include "encode/encode.h"
#include "encode/pieces.h"

/* A compute encoder is a pass of its own: its dispatches in one chain of COMPUTE jobs, submitted and waited for as a
 * render pass is, between the passes before and after it. */
NmbEncoder *
mmd_compute_encoder_new(NmbCommandBuffer *cb)
{
   if (cb->committed || cb->open) {
      MMD_REFUSE(MM_DRIVER ": an encoder on a committed command buffer or beside an open one");
      return NULL;
   }
   NmbEncoder *e = mo_encoder_take(cb);
   if (!e) {
      MMD_REFUSE(MM_DRIVER ": out of memory");
      return NULL;
   }
   if (!(e->pass = mm_compute_begin(cb->queue->device->dev))) {
      mo_encoder_return(cb, e);
      MMD_REFUSE(MM_DRIVER ": out of memory");
      return NULL;
   }
   e->compute = true;
   cb->open = e;
   return e;
}

bool
mmd_compute_set_pipeline(NmbEncoder *e, NmbComputePipeline *cp)
{
   if (!e || !e->compute) {
      MMD_REFUSE(MM_DRIVER ": setComputePipelineState: outside a compute encoder");
      return false;
   }
   e->kernel = cp;
   return true;
}

/* setThreadgroupMemoryLength:atIndex: -- the kernel's [[threadgroup(0)]] argument (the front end takes one, at
 * index 0); Metal wants a multiple of 16 bytes. */
bool
mmd_compute_set_threadgroup_memory(NmbEncoder *e, uint32_t length, uint32_t index)
{
   if (!e || !e->compute) {
      MMD_REFUSE(MM_DRIVER ": setThreadgroupMemoryLength: outside a compute encoder");
      return false;
   }
   if (index != 0) {
      MMD_REFUSE(MM_DRIVER ": not supported: threadgroup memory at index %u (a kernel's [[threadgroup(0)]] only)",
                 index);
      return false;
   }
   if (length % 16 || length > MM_DISPATCH_MAX_WLS) {
      MMD_REFUSE(MM_DRIVER ": %u bytes of threadgroup memory (a multiple of 16, at most %u)", length,
                 MM_DISPATCH_MAX_WLS);
      return false;
   }
   e->threadgroup_length = length;
   return true;
}

/* a grid that is not whole threadgroups (pieces.h); d has all but the groups */
static bool
dispatch_pieces(NmbEncoder *e, struct mm_dispatch *d, const uint64_t size[3], const uint64_t per_group[3])
{
   struct mo_piece piece[MO_PIECES_MOST];
   const unsigned n = mo_pieces(piece, size, per_group);
   for (unsigned i = 0; i < n; i++) {
      memcpy(d->groups, piece[i].groups, sizeof(d->groups));
      memcpy(d->group_size, piece[i].size, sizeof(d->group_size));
      d->piece = &piece[i].at;
      if (!mm_pass_dispatch(e->pass, d))
         return false;
   }
   return true;
}

/* dispatchThreadgroups: (threads false: size is the grid in threadgroups) and dispatchThreads: (true: in threads).
 * A grid of threads that is not whole threadgroups needs non-uniform threadgroups: it goes to the GPU in pieces
 * (pieces.h), or, where the driver below cannot take those, is refused by name rather than rounded up into threads the
 * kernel would not expect. */
bool
mmd_compute_dispatch(NmbEncoder *e, const uint64_t size[3], const uint64_t per_group[3], bool threads)
{
   if (!e || !e->compute) {
      MMD_REFUSE(MM_DRIVER ": a dispatch outside a compute encoder");
      return false;
   }
   if (!e->kernel) {
      MMD_REFUSE(MM_DRIVER ": a dispatch without a compute pipeline state");
      return false;
   }
   struct mm_dispatch d = {.kernel = e->kernel->k, .threadgroup_length = e->threadgroup_length};
   uint64_t threads_in_group = 1;
   bool uneven = false;
   for (unsigned i = 0; i < 3; i++) {
      if (!per_group[i] || per_group[i] > MM_THREADS_PER_GROUP) {
         MMD_REFUSE(MM_DRIVER ": a threadgroup of %llux%llux%llu threads", (unsigned long long)per_group[0],
                    (unsigned long long)per_group[1], (unsigned long long)per_group[2]);
         return false;
      }
      threads_in_group *= per_group[i];
      uint64_t groups = size[i];
      if (threads) {
         if (size[i] % per_group[i] && !mm_dispatch_takes_pieces()) {
            MMD_REFUSE(MM_DRIVER ": not supported: dispatchThreads: of %llux%llux%llu in threadgroups of "
                       "%llux%llux%llu (non-uniform threadgroups)", (unsigned long long)size[0],
                       (unsigned long long)size[1], (unsigned long long)size[2], (unsigned long long)per_group[0],
                       (unsigned long long)per_group[1], (unsigned long long)per_group[2]);
            return false;
         }
         uneven |= size[i] % per_group[i] != 0;
         groups = size[i] / per_group[i] + (size[i] % per_group[i] != 0);
      }
      if (groups > UINT32_MAX || (threads && size[i] > UINT32_MAX)) {
         MMD_REFUSE(MM_DRIVER ": a grid of %llu threadgroups along %c", (unsigned long long)groups, "xyz"[i]);
         return false;
      }
      d.groups[i] = (uint32_t)groups;
      d.group_size[i] = (uint32_t)per_group[i];
   }
   if (threads_in_group > e->kernel->max_threads) {
      MMD_REFUSE(MM_DRIVER ": %llu threads in a threadgroup, past the pipeline's %llu",
                 (unsigned long long)threads_in_group, (unsigned long long)e->kernel->max_threads);
      return false;
   }
   memcpy(d.buffers, e->bind[0], sizeof(d.buffers));
   d.texture_count = MM_MAX_TEXTURES;
   d.sampler_count = MM_MAX_SAMPLERS;
   struct mm_image *null_image = mo_null_image(e->cb->queue->device, MO_NULL_2D);
   struct mm_image *null_3d = e->kernel->textures_3d ? mo_null_image(e->cb->queue->device, MO_NULL_3D) : null_image;
   struct mm_image *null_cube =
      e->kernel->textures_cube ? mo_null_image(e->cb->queue->device, MO_NULL_CUBE) : null_image;
   if (!null_image || !null_3d || !null_cube)
      return false;
   for (unsigned i = 0; i < MM_MAX_TEXTURES; i++) /* mo_null_image */
      d.textures[i] = e->textures[0][i]                      ? e->textures[0][i]
                      : (e->kernel->textures_3d >> i) & 1    ? null_3d
                      : (e->kernel->textures_cube >> i) & 1  ? null_cube
                                                             : null_image;
   d.written = e->tex_mask[0]; /* MM_VISIBLE: a kernel writes the textures the encoder bound, never the null image */
   mo_samplers_bind(&e->kernel->samplers, e->samplers[0], d.samplers, d.sampler_count);
   struct mo_bound to = {d.buffers, NULL, d.textures, d.samplers, &d.written};
   if (!mo_argbuf_bind(e, 0, mm_kernel_argbuf(e->kernel->k), e->kernel->samplers.filler, &to))
      return false;
   mm_set_call("compute_dispatch");
   if (uneven ? !dispatch_pieces(e, &d, size, per_group) : !mm_pass_dispatch(e->pass, &d))
      return false;
   mm_set_call(NULL);
   return true;
}
