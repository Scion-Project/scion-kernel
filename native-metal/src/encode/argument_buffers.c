/* SPDX-License-Identifier: MIT */
/* Argument buffers: what their bytes name, put where the function looks for it (mm_argbuf.h). A draw reads them when it is
 * encoded. Metal lets a program write them as late as the commit, and a kernel of an earlier pass write them on the GPU:
 * neither is seen here. */
#include "device/device.h"
#include "memory/memory.h"
#include "texture/texture.h"
#include "queue/queue.h"
#include "encode/encode.h"

/* The eight bytes, or 0, which is nothing's name: the set is not bound, too short, or memory the CPU does not see */
static uint64_t
mo_argbuf_read(const NmbEncoder *e, unsigned stage, const struct mm_argbuf_member *m)
{
   const struct mm_buffer_binding *set = &e->bind[stage][m->set];
   uint64_t name = 0;
   if (set->cpu && set->size >= sizeof(name) && m->offset <= set->size - sizeof(name))
      memcpy(&name, (const char *)set->cpu + m->offset, sizeof(name));
   return name;
}

static void
mo_argbuf_buffer(struct mo_named *named, uint64_t name, uint8_t index, const struct mo_bound *to)
{
   uint64_t at = 0;
   NmbBuffer *b = name ? mo_name_find(named, &named->buffers, name, &at) : NULL;
   to->buffers[index] = mo_buffer_bound(b, at);
   if (to->buffer_mask)
      *to->buffer_mask = b ? *to->buffer_mask | 1u << index : *to->buffer_mask & ~(1u << index);
}

static bool
mo_argbuf_texture(NmbEncoder *e, struct mo_named *named, uint64_t name, const struct mm_argbuf_member *m,
                  const struct mo_bound *to)
{
   static const enum mo_null_kind nulls[] = {
      [MM_ARGBUF_2D] = MO_NULL_2D, [MM_ARGBUF_3D] = MO_NULL_3D, [MM_ARGBUF_CUBE] = MO_NULL_CUBE};
   uint64_t at;
   NmbTexture *t = name ? mo_name_find(named, &named->textures, name, &at) : NULL;
   if (t && !mo_texture_bound(e, t, m->index))
      return false;
   to->textures[m->index] = t ? t->image : mo_null_image(e->cb->queue->device, nulls[m->shape]);
   if (to->written)
      *to->written = t ? *to->written | 1u << m->index : *to->written & ~(1u << m->index);
   return to->textures[m->index] != NULL;
}

bool
mo_argbuf_bind(NmbEncoder *e, unsigned stage, const struct mm_argbuf *argbuf, struct mm_sampler *filler,
               const struct mo_bound *to)
{
   struct mo_named *named = &e->cb->queue->device->named;
   for (unsigned i = 0; argbuf && i < argbuf->count; i++) {
      const struct mm_argbuf_member *m = &argbuf->member[i];
      const uint64_t name = mo_argbuf_read(e, stage, m);
      uint64_t at;
      if (m->kind == MM_ARGBUF_BUFFER) {
         mo_argbuf_buffer(named, name, m->index, to);
      } else if (m->kind == MM_ARGBUF_SAMPLER) {
         const NmbSampler *s = name ? mo_name_find(named, &named->samplers, name, &at) : NULL;
         to->samplers[m->index] = s ? s->s : filler;
      } else if (!mo_argbuf_texture(e, named, name, m, to)) {
         return false;
      }
   }
   return true;
}
