/* SPDX-License-Identifier: MIT */
/* Memory used again holds another texture's texels: zeroed before the first use that could read them. */
#include "device/device.h"
#include "mm_texels.h"
#include "texture/texture.h"

void
mm_objects_texture_zero_stats(NmbDevice *d, uint64_t *zeroed, uint64_t *zeroed_bytes, uint64_t *overwritten)
{
   struct mo_res_cache *c = &d->res_cache;
   pthread_mutex_lock(&c->lock);
   *zeroed = c->zeroed;
   *zeroed_bytes = c->zeroed_bytes;
   *overwritten = c->overwritten;
   pthread_mutex_unlock(&c->lock);
}

/* Recycled levels [first, first + count) of the texture o whose memory it is zeroed (a 2D texture's levels each, at
 * their offsets and rows; any other texture's whole memory) */

static void
mo_texture_zero_levels(NmbTexture *o, unsigned first, unsigned count)
{
   uint64_t bytes = 0;
   if (o->desc.type != 2 || o->desc.levels > 16) {
      if (!(o->stale & 1))
         return;
      o->stale = 0;
      memset(o->bo.cpu, 0, o->bo.size);
      bytes = o->bo.size;
   } else {
      for (unsigned l = first; l < first + count && l < o->desc.levels; l++) {
         if (!(o->stale & (1u << l)))
            continue;
         o->stale &= (uint16_t)~(1u << l);
         uint32_t w, h, pitch;
         uint64_t offset;
         if (o->desc.levels == 1) {
            memset(o->bo.cpu, 0, o->bo.size);
            bytes += o->bo.size;
            continue;
         }
         mm_image_level(o->image, l, &w, &h, &offset, &pitch);
         uint32_t bw, bh;
         mo_block(mo_texture_format(o), &bw, &bh);
         const uint64_t len = mm_image_ordered(o->image) ? mm_image_level_bytes(o->image, l)
                                                         : (uint64_t)pitch * ((h + bh - 1) / bh);
         if (offset < o->bo.size) {
            const uint64_t n = len < o->bo.size - offset ? len : o->bo.size - offset;
            memset((uint8_t *)o->bo.cpu + offset, 0, n);
            bytes += n;
         }
      }
   }
   if (!bytes)
      return;
   struct mo_res_cache *c = &o->device->res_cache;
   pthread_mutex_lock(&c->lock);
   c->zeroed++;
   c->zeroed_bytes += bytes;
   pthread_mutex_unlock(&c->lock);
}

/* Before a use of levels [first, first + count) of t (a view's own levels) that reads or keeps any of their bytes:
 * the recycled ones zeroed, as a new kernel buffer is. The memory is free of the GPU (the cache takes a buffer back
 * only once its last command buffer completed), and every pass of a command buffer runs after its encoding, so the
 * CPU's zeroes come before any GPU write of it. */
void
mo_texture_fresh(const NmbTexture *t, unsigned first, unsigned count)
{
   NmbTexture *o = mo_texture_owner(t);
   if (!o || !o->stale)
      return;
   mo_texture_zero_levels(o, t->first_level + first, count);
}

void
mo_texture_fresh_all(const NmbTexture *t)
{
   mo_texture_fresh(t, 0, (unsigned)t->desc.levels);
}

/* A first use that writes every byte of level l of t (a store of a whole level of a 2D texture, a replace of all of
 * it): nothing of that level to zero */
void
mo_texture_written(const NmbTexture *t, unsigned l)
{
   NmbTexture *o = mo_texture_owner(t);
   if (!o || !o->stale)
      return;
   l += t->first_level;
   if (o->desc.type != 2 || o->desc.levels > 16 || !(o->stale & (1u << l))) {
      if (o->desc.type != 2 || o->desc.levels > 16)
         mo_texture_fresh_all(t);
      return;
   }
   o->stale &= (uint16_t)~(1u << l);
   struct mo_res_cache *c = &o->device->res_cache;
   pthread_mutex_lock(&c->lock);
   c->overwritten++;
   pthread_mutex_unlock(&c->lock);
}
