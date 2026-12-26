/* SPDX-License-Identifier: MIT */
/* Argument buffers: what their bytes name, put where the function looks for it (mm_argbuf.h). A draw reads them when it is
 * encoded. Metal lets a program write them as late as the commit, and a kernel of an earlier pass write them on the GPU:
 * neither is seen here.
 *
 * Metal wants a program to say what a set names (useResource:, a heap, a residency set), and the frontend holds what is said.
 * What is found is held here all the same, until the command buffer is over: a program that did not say it, or whose
 * frontend does not hear it, must not have the GPU read memory that is somebody else's by then. */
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
mo_let_buffer(void *buffer)
{
   mmd_buffer_release(buffer);
}

static void
mo_let_texture(void *texture)
{
   mmd_texture_release(texture);
}

static void
mo_let_sampler(void *sampler)
{
   mmd_sampler_release(sampler);
}

/* What NAME is of, held by the command buffer. NULL: nobody's. False: no memory to hold it */
static bool
mo_argbuf_find(NmbEncoder *e, const struct mo_names *names, uint64_t name, void (*let_go)(void *), void **object,
               uint64_t *at)
{
   *object = name ? mo_name_find(&e->cb->queue->device->named, names, name, at) : NULL;
   return !*object || mo_hold(&e->cb->holds, *object, let_go);
}

static bool
mo_argbuf_buffer(NmbEncoder *e, const struct mo_names *names, uint64_t name, uint8_t index, const struct mo_bound *to)
{
   uint64_t at = 0;
   void *b;
   if (!mo_argbuf_find(e, names, name, mo_let_buffer, &b, &at))
      return false;
   to->buffers[index] = mo_buffer_bound(b, at);
   if (to->buffer_mask)
      *to->buffer_mask = b ? *to->buffer_mask | 1u << index : *to->buffer_mask & ~(1u << index);
   return true;
}

static bool
mo_argbuf_texture(NmbEncoder *e, const struct mo_names *names, uint64_t name, const struct mm_argbuf_member *m,
                  const struct mo_bound *to)
{
   static const enum mo_null_kind nulls[] = {
      [MM_ARGBUF_2D] = MO_NULL_2D, [MM_ARGBUF_3D] = MO_NULL_3D, [MM_ARGBUF_CUBE] = MO_NULL_CUBE};
   uint64_t at;
   void *found;
   if (!mo_argbuf_find(e, names, name, mo_let_texture, &found, &at))
      return false;
   NmbTexture *t = found;
   if (t && !mo_texture_bound(e, t, m->index))
      return false;
   to->textures[m->index] = t ? t->image : mo_null_image(e->cb->queue->device, nulls[m->shape]);
   if (to->written)
      *to->written = t ? *to->written | 1u << m->index : *to->written & ~(1u << m->index);
   return to->textures[m->index] != NULL;
}

static bool
mo_argbuf_sampler(NmbEncoder *e, const struct mo_names *names, uint64_t name, uint8_t index, struct mm_sampler *filler,
                  const struct mo_bound *to)
{
   uint64_t at;
   void *s;
   if (!mo_argbuf_find(e, names, name, mo_let_sampler, &s, &at))
      return false;
   to->samplers[index] = s ? ((NmbSampler *)s)->s : filler;
   return true;
}

bool
mo_argbuf_bind(NmbEncoder *e, unsigned stage, const struct mm_argbuf *argbuf, struct mm_sampler *filler,
               const struct mo_bound *to)
{
   const struct mo_named *named = &e->cb->queue->device->named;
   for (unsigned i = 0; argbuf && i < argbuf->count; i++) {
      const struct mm_argbuf_member *m = &argbuf->member[i];
      const uint64_t name = mo_argbuf_read(e, stage, m);
      if (!(m->kind == MM_ARGBUF_BUFFER ? mo_argbuf_buffer(e, &named->buffers, name, m->index, to)
            : m->kind == MM_ARGBUF_SAMPLER ? mo_argbuf_sampler(e, &named->samplers, name, m->index, filler, to)
                                           : mo_argbuf_texture(e, &named->textures, name, m, to)))
         return false;
   }
   return true;
}
