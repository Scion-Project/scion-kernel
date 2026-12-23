/* SPDX-License-Identifier: MIT */
/* Views of a texture: another format, some of its levels or layers, its components in another order. */
#include "held/held.h"

/* newTextureViewWithPixelFormat:[textureType:levels:slices:] -- the same memory, some of its levels, as a format of the
 * same size; a 2D view of the one slice. The view holds its texture until it goes. */
NmbTexture *
mmd_texture_new_view(NmbTexture *t, uint64_t format, uint64_t kind, const uint64_t levels[2], const uint64_t slices[2],
                     bool whole)
{
   if (!t) {
      MMD_REFUSE(MM_DRIVER ": a view of no texture");
      return NULL;
   }
   const uint64_t first = whole ? 0 : levels[0], count = whole ? t->desc.levels : levels[1];
   if (t->stencil) {
      /* Depth32Float_Stencil8 (MM_DEPTH): X32_Stencil8 views its Stencil8 half; the whole texture as itself is the
       * texture (one more reference: the same memory, levels and format) */
      if (format == 261 /* MTLPixelFormatX32_Stencil8 */) {
         NmbTexture *v = mmd_texture_new_view(t->stencil, 253, kind, levels, slices, whole);
         if (v)
            v->desc.format = 261;
         return v;
      }
      if (format == 260 && kind == t->desc.type && (whole || (first == 0 && count == t->desc.levels &&
                                                             slices[0] == 0 && slices[1] == 1))) {
         t->refs++;
         return t;
      }
      MMD_REFUSE(MM_DRIVER ": not supported: a view as format %llu, levels %llu+%llu of a Depth32Float_Stencil8 texture "
                 "(MM_DEPTH: X32_Stencil8, or the whole texture as itself)", (unsigned long long)format,
                 (unsigned long long)first, (unsigned long long)count);
      return NULL;
   }
   /* held formats (mo_held_format) on both sides of a view: a held format views RGBA16Float memory (a held texture's or
    * an RGBA16Float one's, as the frontend's DEXR does), and a held texture is viewed only as RGBA16Float or held */
   const uint64_t held = mo_held_format(format), memory = mo_texture_format(t);
   const bool held_ok = (held == format || memory == 115) && (memory == t->desc.format || held == 115);
   if (!whole && (kind != t->desc.type || (kind != 2 /* MTLTextureType2D */ && kind != 0 /* 1D */) || slices[0] != 0 ||
                  slices[1] != 1)) {
      MMD_REFUSE(MM_DRIVER ": not supported: a view of type %llu, slices %llu+%llu of a texture of type %llu (M3: 2D "
                 "views of a 2D texture's one slice, 1D views of a 1D texture)", (unsigned long long)kind,
                 (unsigned long long)slices[0], (unsigned long long)slices[1], (unsigned long long)t->desc.type);
      return NULL;
   }
   if ((mo_ycc_format(format, NULL) || mo_ycc_format(t->desc.format, NULL)) && format != t->desc.format) {
      /* a converted YCbCr texture as its _sRGB twin (or back), whole: another conversion over the same planes, as the
       * bridge makes it */
      NmbTexture *r = mo_xr_root(t);
      const bool twin = r && r->xr->is_ycc && r == t && whole && (format == t->desc.format + 20 ||
                        format + 20 == t->desc.format) && t->desc.format >= 500 && t->desc.format <= 530 &&
                        format >= 500 && format <= 530 && mo_ycc_format(format, NULL);
      if (!twin) {
         MMD_REFUSE(MM_DRIVER ": not supported: a view as format %llu of a texture of format %llu (N13: a two-plane "
                    "YCbCr texture is viewed as its own format, or a converted one whole as its _sRGB twin)",
                    (unsigned long long)format, (unsigned long long)t->desc.format);
         return NULL;
      }
      struct NmbTextureDescriptor vd = t->desc;
      vd.format = format;
      NmbTexture *v = mo_texture_new_ycc((NmbBuffer *)r->xr->buffer, &vd, &r->xr->sp, r->xr->matrix);
      if (!v) {
         mm_set_call("texture_new_view");
         return NULL;
      }
      v->keep = t;
      t->refs++;
      return v;
   }
   uint32_t vbw, vbh, tbw, tbh;
   const uint32_t vbb = mo_block(held, &vbw, &vbh), tbb = mo_block(memory, &tbw, &tbh);
   if ((mo_compressed(format) || mo_compressed(t->desc.format)) && format != t->desc.format) {
      MMD_REFUSE(MM_DRIVER ": not supported: a view as format %llu of a texture of format %llu (N11: a compressed "
                 "texture is viewed as its own format only)", (unsigned long long)format,
                 (unsigned long long)t->desc.format);
      return NULL;
   }
   if (!vbb || vbb != tbb || vbw != tbw || vbh != tbh || !held_ok || !count ||
       first >= t->desc.levels || count > t->desc.levels - first) {
      MMD_REFUSE(MM_DRIVER ": not supported: a view of levels %llu+%llu as format %llu of a texture of %llu levels "
                 "as format %llu (M2: levels it has, a format of the same size)", (unsigned long long)first,
                 (unsigned long long)count, (unsigned long long)format, (unsigned long long)t->desc.levels,
                 (unsigned long long)t->desc.format);
      return NULL;
   }
   mo_texture_owner(t)->afbc_used = true;
   NmbTexture *v = calloc(1, sizeof(*v));
   if (!v || !(v->image = mm_image_new_view(t->image, held, (unsigned)first, (unsigned)(first + count - 1)))) {
      if (v)
         mm_set_call("texture_new_view");
      else
         MMD_REFUSE(MM_DRIVER ": out of memory");
      free(v);
      return NULL;
   }
   v->device = t->device;
   v->on = t->on;
   v->base = t->base;
   v->of = t;
   v->first_level = t->first_level + (unsigned)first;
   v->refs = 1;
   t->refs++;
   v->desc = t->desc;
   v->desc.format = format;
   v->desc.levels = count;
   uint32_t w, h, pitch;
   mm_image_level(v->image, 0, &w, &h, NULL, &pitch);
   v->desc.width = w;
   v->desc.height = h;
   v->row_pitch = pitch;
   return v;
}

/* Metal's swizzle of a texture the frontend has just made or taken from its pool: a descriptor's (newTextureWithDescriptor:
 * and its variants, d.swizzle) or a view's (newTextureViewWithPixelFormat:textureType:levels:slices:swizzle:, a view
 * descriptor's). `swizzle` is MTLTextureSwizzleChannels as four bytes, red's lowest; 0x05040302 (or 0) is the identity.
 * Sampling reads through it (mm_image_swizzle); attachments and kernels' writes are unchanged, as in Metal. A texture
 * another object holds (a view of it, or a view that is the texture itself) and a Depth32Float_Stencil8 are refused,
 * since the swizzle would reach them too. Exported beside the ABI: the frontend's dispatch looks it up, and without it
 * (the bridge, an older library) textures read unswizzled as before. */
bool
mm_texture_swizzle(NmbTexture *t, uint64_t swizzle)
{
   if (!t || !t->image) {
      mm_set_call("texture_swizzle");
      mm_set_error(MM_DRIVER ": not supported: a swizzle of no texture");
      return false;
   }
   const uint32_t word = swizzle == 0x05040302u ? 0 : (uint32_t)swizzle;
   if (word == t->swizzle)
      return true;
   if ((swizzle >> 32) || t->stencil || t->refs > 1) {
      mm_set_call("texture_swizzle");
      mm_set_error(MM_DRIVER ": not supported: swizzle %016llx of a texture %s", (unsigned long long)swizzle,
                   (swizzle >> 32) ? "(not four bytes)" : t->stencil ? "of format Depth32Float_Stencil8" :
                                                                       "another object holds (a view of it)");
      return false;
   }
   if (!mm_image_swizzle(t->image, word)) {
      mm_set_call("texture_swizzle");
      return false;
   }
   t->swizzle = word;
   return true;
}

/* The one level of a render pass attachment: the texture's own image for its level 0, a view made once for another. */
struct mm_image *
mo_texture_level_image(NmbTexture *t, uint64_t level)
{
   if (level >= t->desc.levels || level >= sizeof(t->level_view) / sizeof(t->level_view[0]))
      return NULL;
   mo_texture_owner(t)->afbc_used = true;
   if (t->desc.levels == 1)
      return t->image;
   if (!t->level_view[level])
      t->level_view[level] = mm_image_new_view(t->image, 0, (unsigned)level, (unsigned)level);
   return t->level_view[level];
}

/* One slice of one level of a 2D array as a render pass's target: a 2D view of that layer, made once (the slice of any
 * other texture is its level's image, slice 0 only) */
struct mm_image *
mo_texture_slice_image(NmbTexture *t, uint64_t level, uint64_t slice)
{
   const unsigned layers = mm_image_layers(t->image);
   if (t->desc.type != 3 /* MTLTextureType2DArray */ || layers < 2)
      return slice ? NULL : mo_texture_level_image(t, level);
   if (level >= t->desc.levels || slice >= layers)
      return NULL;
   if (!t->layer_view && !(t->layer_view = calloc((size_t)layers * t->desc.levels, sizeof(*t->layer_view))))
      return NULL;
   struct mm_image **v = &t->layer_view[slice * t->desc.levels + level];
   if (!*v)
      *v = mm_image_new_layer_view(t->image, (unsigned)slice, (unsigned)level);
   return *v;
}
