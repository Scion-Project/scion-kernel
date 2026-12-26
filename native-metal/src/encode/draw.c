/* SPDX-License-Identifier: MIT */
/* Draws. */
#include "texture/texture.h"
#include "pipeline/pipeline.h"
#include "queue/queue.h"
#include "encode/encode.h"

struct mm_image *
mo_null_image(NmbDevice *d, enum mo_null_kind kind)
{
   struct mm_image **cache = kind == MO_NULL_3D ? &d->null_image_3d : kind == MO_NULL_CUBE ? &d->null_image_cube
                                                                                           : &d->null_image;
   struct mm_image *cached = __atomic_load_n(cache, __ATOMIC_ACQUIRE);
   if (cached)
      return cached;
   pthread_mutex_lock(&d->stats_lock);
   NmbTexture **slot = kind == MO_NULL_3D     ? &d->null_texture_3d
                       : kind == MO_NULL_CUBE ? &d->null_texture_cube
                                              : &d->null_texture;
   if (!*slot) {
      const struct NmbTextureDescriptor desc = {.type = kind == MO_NULL_3D     ? 7
                                                        : kind == MO_NULL_CUBE ? 5 /* six 1x1 faces */
                                                                               : 2,
                                                .format = 70 /* RGBA8Unorm */, .width = 1,
                                                .height = 1, .depth = 1, .levels = 1, .samples = 1, .array_length = 1,
                                                .usage = 1};
      *slot = mmd_texture_new(d, &desc);
      if (*slot && (*slot)->bo.cpu)
         memset((*slot)->bo.cpu, 0, (*slot)->bo.size);
   }
   struct mm_image *image = *slot ? (*slot)->image : NULL;
   if (image)
      __atomic_store_n(cache, image, __ATOMIC_RELEASE);
   pthread_mutex_unlock(&d->stats_lock);
   return image;
}

static bool
mo_bind_stage_textures(NmbDevice *dev, const struct mo_stage_textures *st, struct mm_image *const bound_t[MM_MAX_TEXTURES],
                       struct mm_sampler *const bound_s[MM_MAX_SAMPLERS], struct mm_image *out_t[MM_MAX_TEXTURES],
                       struct mm_sampler *out_s[MM_MAX_SAMPLERS], uint32_t *out_ntex, uint32_t *out_nsamp)
{
   *out_ntex = st->tex_count;
   *out_nsamp = st->samp_count;
   if (st->tex_count) {
      struct mm_image *null_image = mo_null_image(dev, MO_NULL_2D);
      struct mm_image *null_3d = st->d3 ? mo_null_image(dev, MO_NULL_3D) : null_image;
      struct mm_image *null_cube = st->cube ? mo_null_image(dev, MO_NULL_CUBE) : null_image;
      if (!null_image || !null_3d || !null_cube)
         return false;
      for (uint32_t i = 0; i < st->tex_count; i++)
         out_t[i] = bound_t[i]            ? bound_t[i]
                    : (st->d3 >> i) & 1   ? null_3d
                    : (st->cube >> i) & 1 ? null_cube
                                          : null_image;
   }
   if (st->samp_count)
      mo_samplers_bind(&st->samplers, bound_s, out_s, st->samp_count);
   return true;
}

static bool
mo_draw(NmbEncoder *e, struct mm_draw *d, uint32_t instances, uint32_t base_instance)
{
   if (!e->pass || e->compute) {
      MMD_REFUSE(MM_DRIVER ": a draw in a %s encoder", e->compute ? "compute" : "blit");
      return false;
   }
   if (instances == 0)
      return true; /* Metal draws nothing */
   d->instance_count = instances;
   d->base_instance = base_instance;
   if (!e->pipeline) {
      MMD_REFUSE(MM_DRIVER ": a draw without a render pipeline state");
      return false;
   }
   NmbRenderPipeline *rp = e->pipeline;
   d->pipeline = rp->p;
   if (e->scissor_empty)
      return true; /* an empty scissor: nothing of the draw is inside it */
   const bool polygon = d->primitive == MM_PRIM_TRIANGLE || d->primitive == MM_PRIM_TRIANGLE_STRIP;
   d->cull_front = polygon && e->cull_mode == MO_CULL_FRONT;
   d->cull_back = polygon && e->cull_mode == MO_CULL_BACK;
   d->front_ccw = e->winding == MO_WINDING_CCW;
   d->buffer_mask_valid = true;
   for (unsigned s = 0; s < 2; s++) {
      uint32_t m = e->bind_mask[s];
      d->buffer_mask[s] = m;
      while (m) {
         const unsigned i = (unsigned)__builtin_ctz(m);
         m &= m - 1;
         d->buffers[s][i] = e->bind[s][i];
      }
   }
   memcpy(d->blend_color, e->blend_color, sizeof(d->blend_color));
   for (unsigned s = 0; s < rp->slots; s++) {
      const uint32_t idx = rp->slot_buffer[s];
      d->vertex_buffers[s] = e->vb[idx];
      d->vertex_buffer_size[s] = e->vb_size[idx];
      d->vertex_bytes[s] = d->vertex_buffers[s] ? NULL : ((e->bind_mask[0] >> idx) & 1 ? e->bind[0][idx].cpu : NULL);
   }
   NmbDevice *dev = e->cb->queue->device;
   if (!mo_bind_stage_textures(dev, &rp->stages[0], e->textures[0], e->samplers[0], d->vs_textures, d->vs_samplers,
                               &d->vs_texture_count, &d->vs_sampler_count) ||
       !mo_bind_stage_textures(dev, &rp->stages[1], e->textures[1], e->samplers[1], d->textures, d->samplers,
                               &d->texture_count, &d->sampler_count))
      return false;
   struct mo_bound to[2] = {
      {d->buffers[0], &d->buffer_mask[0], d->vs_textures, d->vs_samplers, NULL},
      {d->buffers[1], &d->buffer_mask[1], d->textures, d->samplers, NULL},
   };
   for (unsigned s = 0; s < 2; s++)
      if (!mo_argbuf_bind(e, s, mm_pipeline_argbuf(rp->p, s), rp->stages[s].samplers.filler, &to[s]))
         return false;
   memcpy(d->viewport, e->viewport, sizeof(d->viewport));
   memcpy(d->scissor, e->scissor, sizeof(d->scissor));
   /* MM_DEPTH: the encoder's depth/stencil state, stencil references and depth bias, for a pass with a depth or a
    * stencil attachment (mm_pass_draw ignores it in any other) */
   memset(&d->zs, 0, sizeof(d->zs));
   d->zs.set = e->ds_set;
   d->zs.state = e->ds;
   d->zs.reference_front = (uint8_t)e->stencil_ref[0];
   d->zs.reference_back = (uint8_t)e->stencil_ref[1];
   d->zs.bias = e->depth_bias[0];
   d->zs.slope_scale = e->depth_bias[1];
   d->zs.bias_clamp = e->depth_bias[2];
   return mm_pass_draw(e->pass, d);
}

bool
mmd_render_draw(NmbEncoder *e, uint64_t primitive, uint32_t start, uint32_t count, uint32_t instances,
                uint32_t base_instance)
{
   struct mm_draw d;
   d.primitive = (uint32_t)primitive;
   d.vertex_start = start;
   d.vertex_count = count;
   d.index_size = 0;
   d.index_gpu = 0;
   d.index_cpu = NULL;
   d.base_vertex = 0;
   return mo_draw(e, &d, instances, base_instance);
}

/* index_type: MTLIndexTypeUInt16 (0) or UInt32 (1). The indices' range is read on the CPU (mm_pass_draw): the buffer
 * must be mapped, as Metal's shared and managed buffers are. */
bool
mmd_render_draw_indexed(NmbEncoder *e, uint64_t primitive, uint32_t count, uint64_t index_type, NmbBuffer *indices,
                        uint64_t offset, uint32_t instances, int32_t base_vertex, uint32_t base_instance)
{
   const uint32_t size = index_type == 0 ? 2 : index_type == 1 ? 4 : 0;
   if (!size || !indices) {
      MMD_REFUSE(MM_DRIVER ": an indexed draw with index type %llu and %s index buffer", (unsigned long long)index_type,
                 indices ? "an" : "no");
      return false;
   }
   if (offset % size || offset > indices->length || (uint64_t)count * size > indices->length - offset) {
      MMD_REFUSE(MM_DRIVER ": %u indices at offset %llu do not fit the index buffer (%llu bytes)", count,
                 (unsigned long long)offset, (unsigned long long)indices->length);
      return false;
   }
   struct mm_draw d;
   d.primitive = (uint32_t)primitive;
   d.vertex_start = 0;
   d.vertex_count = count;
   d.index_size = size;
   d.index_gpu = indices->bo.gpu + offset;
   d.index_cpu = indices->bo.cpu ? (const char *)indices->bo.cpu + offset : NULL;
   d.base_vertex = base_vertex;
   return mo_draw(e, &d, instances, base_instance);
}
