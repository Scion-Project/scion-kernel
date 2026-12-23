/* SPDX-License-Identifier: MIT */
/* Texels copied to and from a texture by the CPU, at once. */
#include "device/device.h"
#include "texture/order.h"
#include "texture/texture.h"

/* The CPU address of a texture's memory (a view's: its texture's), NULL for a memoryless one. */
uint8_t *
mo_texture_cpu(const NmbTexture *t)
{
   if (t->of)
      return mo_texture_cpu(t->of);
   return t->on ? (uint8_t *)t->on->bo.cpu + (t->base - t->on->bo.gpu) : t->bo.cpu;
}

/* A region of a level: inside the level and the caller's bytes; where the level is, its row pitch and (3D) the stride
 * of its z slices. A 1D or 2D texture's region is at z 0, one deep; a 3D one's z slices are bytes_per_image apart in
 * the caller's bytes. A cube's slice is a face (0..5: +X -X +Y -Y +Z -Z), its levels a face stride apart in Mesa's
 * layout. */
static bool
mo_texture_region(const char *call, const NmbTexture *t, const uint64_t region[6], uint64_t level, uint64_t slice,
                  uint64_t bytes_per_row, uint64_t bytes_per_image, uint64_t length, uint64_t *offset,
                  uint32_t *row_pitch, uint64_t *z_stride)
{
   if (t && mo_texture_owner(t)->stencil) {
      /* Depth32Float_Stencil8 (mo_texture_new_d32s8): two images, not Metal's one memory of the pair */
      MO_REFUSE(call, MM_DRIVER ": not supported: the bytes of a Depth32Float_Stencil8 texture (MM_DEPTH: a "
                "Depth32Float and a Stencil8 image; render into it and sample it)");
      return false;
   }
   if (t && t->desc.type == 4 /* MTLTextureType2DMultisample */) {
      MO_REFUSE(call, MM_DRIVER ": not supported: CPU bytes on a 2DMultisample texture");
      return false;
   }
   if (mo_texture_held(t, call, "the CPU's access to"))
      return false;
   uint32_t bw, bh;
   const uint64_t x = region[0], y = region[1], z = region[2], w = region[3], h = region[4],
                  bb = mo_block(t->desc.format, &bw, &bh);
   /* the caller's bytes: rows of texel blocks (a compressed texture's: rows of its blocks) */
   const uint64_t row = (w + bw - 1) / bw * bb, rows = (h + bh - 1) / bh;
   const uint64_t d = region[5] ? region[5] : 1;
   uint32_t lw = 0, lh = 0, ld = 1;
   *z_stride = 0;
   const bool cube = mm_image_is_cube(t->image);
   /* a cube's faces, a 2D array's slices (a view of one slice: that one), Mesa's layers */
   const unsigned layers = t->desc.type == 3 /* MTLTextureType2DArray */ ? (unsigned)t->desc.array_length
                           : cube ? 6 : 1;
   if (level < t->desc.levels) {
      mm_image_level(t->image, (unsigned)level, &lw, &lh, offset, row_pitch);
      mm_image_level_3d(t->image, (unsigned)level, &ld, z_stride);
   }
   const uint64_t image = rows ? bytes_per_row * (rows - 1) + row : 0;
   if (level >= t->desc.levels || slice >= layers || z > ld || d > ld - z || x > lw || w > lw - x || y > lh || h > lh - y ||
       bytes_per_row < row || (d > 1 && bytes_per_image < bytes_per_row * rows) ||
       (h && (d - 1) * bytes_per_image + image > length)) {
      MMD_REFUSE(MM_DRIVER ": a texture region outside the texture or its bytes");
      return false;
   }
   if (!mo_block_region(call, t->desc.format, x, y, w, h, lw, lh))
      return false;
   if (cube || mm_image_layers(t->image) > 1) {
      /* the face or slice: Mesa's layout, also with one level (a view of one slice: from its layer) */
      *offset += mm_image_layer_offset(t->image) + slice * mm_image_face_stride(t->image);
      return true;
   }
   if (t->of || t->desc.levels > 1)
      return true;
   *offset = 0; /* one level over a buffer or an IOSurface: the row pitch it was made with */
   *row_pitch = (uint32_t)t->row_pitch;
   return true;
}

bool
mmd_texture_replace(NmbTexture *t, const uint64_t region[6], uint64_t level, uint64_t slice, const void *bytes,
                    uint64_t bytes_per_row, uint64_t bytes_per_image, uint64_t length)
{
   uint64_t offset, zs;
   uint32_t pitch;
   if (!mo_texture_region("texture_replace", t, region, level, slice, bytes_per_row, bytes_per_image, length, &offset,
                          &pitch, &zs))
      return false;
   if (mm_image_is_afbc(t->image)) {
      MMD_REFUSE(MM_DRIVER ": replaceRegion: on an AFBC private texture");
      return false;
   }
   uint8_t *dst = mo_texture_cpu(t);
   if (!dst) {
      MMD_REFUSE(MM_DRIVER ": replaceRegion: on a memoryless texture");
      return false;
   }
   {
      const NmbTexture *o = mo_texture_owner(t);
      const uint64_t lw = t->desc.width >> level, lh = t->desc.height >> level;
      if (o->desc.type == 2 && region[0] == 0 && region[1] == 0 && region[3] >= (lw ? lw : 1) &&
          region[4] >= (lh ? lh : 1))
         mo_texture_written(t, (unsigned)level); /* every texel of the level: nothing of it to zero */
      else
         mo_texture_fresh(t, (unsigned)level, 1);
   }
   dst += offset;
   uint32_t bw, bh;
   const uint64_t bb = mo_block(t->desc.format, &bw, &bh), depth = region[5] ? region[5] : 1;
   const uint64_t rows = (region[4] + bh - 1) / bh, row = (region[3] + bw - 1) / bw * bb; /* rows of blocks */
   if (mm_image_ordered(t->image)) {
      mo_order_region(t->image, mo_texture_cpu(t), region, level, slice, (void *)bytes, bytes_per_row, bytes_per_image, true);
   } else if (region[0] == 0 && row == pitch && bytes_per_row == pitch) {
      const uint64_t dst_y0 = (region[1] / bh) * pitch;
      if (depth == 1 || bytes_per_image == zs) {
         memcpy(dst + region[2] * zs + dst_y0, bytes, depth * rows * pitch);
      } else {
         for (uint64_t z = 0; z < depth; z++)
            memcpy(dst + (region[2] + z) * zs + dst_y0, (const uint8_t *)bytes + z * bytes_per_image, rows * pitch);
      }
   } else {
      for (uint64_t z = 0; z < depth; z++)
         for (uint64_t r = 0; r < rows; r++)
            memcpy(dst + (region[2] + z) * zs + (region[1] / bh + r) * pitch + region[0] / bw * bb,
                   (const uint8_t *)bytes + z * bytes_per_image + r * bytes_per_row, row);
   }
   const NmbTexture *root = t->of ? t->of : t;
   if (root->on && root->on->bo.imported) {
      pthread_mutex_lock(&root->device->imports_lock);
      root->on->cpu_dirty = true;
      root->on->gpu_writes = 0;
      pthread_mutex_unlock(&root->device->imports_lock);
   }
   mm_write_barrier(); /* P8: the rows out to the GPU before another thread commits a pass that reads them */
   return true;
}

bool
mmd_texture_get_bytes(const NmbTexture *t, void *bytes, uint64_t bytes_per_row, uint64_t bytes_per_image,
                      uint64_t length, const uint64_t region[6], uint64_t level, uint64_t slice)
{
   uint64_t offset, zs;
   uint32_t pitch;
   if (!mo_texture_region("texture_get_bytes", t, region, level, slice, bytes_per_row, bytes_per_image, length,
                          &offset, &pitch, &zs))
      return false;
   const NmbTexture *root = t->of ? t->of : t;
   if (root->on && root->on->bo.imported && t->device->gpu->sync_by_caller && t->device->gpu->ops->sync) {
      const struct mm_range r = {.gpu = root->on->bo.gpu, .size = root->on->bo.size, .written = true};
      t->device->gpu->ops->sync(t->device->gpu->impl, &r, 1);
   }
   if (mm_image_is_afbc(t->image)) {
      MMD_REFUSE(MM_DRIVER ": getBytes: on an AFBC private texture");
      return false;
   }
   mo_texture_fresh(t, (unsigned)level, 1);
   const uint8_t *src = mo_texture_cpu(t);
   if (!src) {
      MMD_REFUSE(MM_DRIVER ": getBytes: on a memoryless texture");
      return false;
   }
   if (mm_image_ordered(t->image)) {
      mo_order_region(t->image, (void *)src, region, level, slice, bytes, bytes_per_row, bytes_per_image, false);
      return true;
   }
   src += offset;
   uint32_t bw, bh;
   const uint64_t bb = mo_block(t->desc.format, &bw, &bh), depth = region[5] ? region[5] : 1;
   const uint64_t rows = (region[4] + bh - 1) / bh, row = (region[3] + bw - 1) / bw * bb; /* rows of blocks */
   for (uint64_t z = 0; z < depth; z++)
      for (uint64_t r = 0; r < rows; r++)
         memcpy((uint8_t *)bytes + z * bytes_per_image + r * bytes_per_row,
                src + (region[2] + z) * zs + (region[1] / bh + r) * pitch + region[0] / bw * bb, row);
   return true;
}

/* A level's place: its size, its offset from mo_texture_cpu() and its row pitch (one-level textures over a buffer or
 * an IOSurface: the pitch they were made with). */
bool
mo_texture_level(const NmbTexture *t, uint64_t level, uint32_t *w, uint32_t *h, uint64_t *offset, uint32_t *pitch)
{
   if (!t || level >= t->desc.levels || !t->image)
      return false;
   mm_image_level(t->image, (unsigned)level, w, h, offset, pitch);
   if (!t->of && t->desc.levels == 1 && !mm_image_is_cube(t->image) && mm_image_layers(t->image) < 2) { /* a cube or an array: Mesa's layout, its first */
      *offset = 0;
      *pitch = (uint32_t)t->row_pitch;
   }
   return true;
}
