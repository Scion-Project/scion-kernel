/* SPDX-License-Identifier: MIT */
/* A render pass begun: its attachments checked and handed to the GPU's own half. */
#include "held/held.h"
#include "queue/queue.h"
#include "encode/encode.h"

NmbEncoder *
mmd_render_encoder_new(NmbCommandBuffer *cb, const struct NmbRenderPassDescriptor *desc)
{
   if (cb->committed || cb->open) {
      MMD_REFUSE("mali-metal: an encoder on a committed command buffer or beside an open one");
      return NULL;
   }
   for (unsigned i = MM_MAX_COLORS; i < 8; i++) {
      if (desc->colors[i].texture) {
         MMD_REFUSE("mali-metal: not supported: colour attachment %u (M2: 0..%u)", i, MM_MAX_COLORS - 1);
         return NULL;
      }
   }
   /* MM_DEPTH=1: depth and stencil attachments (off: the refusal below, as before) */
   const bool zs_on = mm_switch_depth();
   const bool has_zs = desc->depth.texture || desc->stencil.texture;
   /* MM_MSAA=1: passes of four samples (off: the refusal below, as before) */
   const bool msaa_on = mm_switch_msaa();
   /* A pass with no attachments at all (MapKit's SnapshotService): Metal sizes it by renderTargetWidth/Height and
    * defaultRasterSampleCount, and its fragments reach memory only through buffers and textures they write. */
   bool any_color = false;
   for (unsigned i = 0; i < MM_MAX_COLORS; i++)
      any_color |= desc->colors[i].texture != NULL;
   const bool empty = !any_color && !has_zs;
   /* A visibility result buffer is taken: nothing is written to it while the mode is Disabled, and
    * mmd_render_set_visibility_mode refuses Boolean and Counting by name (MapKit's SnapshotService binds one to every
    * pass, N1-N7). The refusal says which part of the pass is not supported. */
   const char *why = NULL;
   if (has_zs && !zs_on)
      why = "a depth/stencil attachment (MM_DEPTH=1 turns them on)";
   else if (!desc->colors[0].texture && !has_zs && !empty)
      why = "colour attachment 0 is not set, another is";
   else if (desc->samples > 1 && !msaa_on)
      why = "more than one sample a pixel (MM_MSAA=1 turns 4 on)";
   else if (desc->array_length > 1)
      why = "more than one layer (renderTargetArrayLength)";
   else if (empty && (!desc->width || !desc->height))
      why = "no attachment and no renderTargetWidth/Height";
   if (why) {
      MMD_REFUSE("mali-metal: not supported: this render pass: %s (M2: colour attachments 0..%u with 0 set, "
                 "depth/stencil with MM_DEPTH, 4 samples with MM_MSAA, one layer; or no attachment at all, with "
                 "renderTargetWidth/Height)", why, MM_MAX_COLORS - 1);
      return NULL;
   }
   /* The pass's samples a pixel: Metal's are its attachments' (2DMultisample textures, MM_MSAA), and
    * defaultRasterSampleCount when it has none; all of them must agree. Off, every attachment has one. */
   uint64_t samples = desc->samples > 1 ? desc->samples : 1;
   if (msaa_on) {
      const struct NmbPassAttachment *all[MM_MAX_COLORS + 2] = {[MM_MAX_COLORS] = &desc->depth, &desc->stencil};
      for (unsigned i = 0; i < MM_MAX_COLORS; i++)
         all[i] = &desc->colors[i];
      bool first = desc->samples <= 1;
      for (unsigned i = 0; i < MM_MAX_COLORS + 2; i++) {
         if (!all[i]->texture)
            continue;
         const uint64_t n = all[i]->texture->desc.samples > 1 ? all[i]->texture->desc.samples : 1;
         if (first) {
            samples = n;
            first = false;
         } else if (n != samples) {
            MMD_REFUSE("mali-metal: a render pass whose attachments are of %llu and %llu samples (%s %u%s)",
                       (unsigned long long)samples, (unsigned long long)n,
                       i < MM_MAX_COLORS ? "colour attachment" : i == MM_MAX_COLORS ? "depth" : "stencil",
                       i < MM_MAX_COLORS ? i : 0, desc->samples > 1 ? ", or defaultRasterSampleCount" : "");
            return NULL;
         }
      }
   }
   const bool msaa = samples > 1;
   struct mm_pass_desc pd = {
      .width = (uint32_t)desc->width,
      .height = (uint32_t)desc->height,
      /* the encoder takes 4 and refuses any other count by name */
      .sample_count = msaa ? (samples > UINT32_MAX ? UINT32_MAX : (uint32_t)samples) : 0,
   };
   const struct NmbPassAttachment *zs_att[2] = {&desc->depth, &desc->stencil};
   static const char *const zs_name[2] = {"depth", "stencil"};
   for (unsigned i = 0; i < 2; i++) {
      const struct NmbPassAttachment *a = zs_att[i];
      if (!a->texture)
         continue;
      /* Depth32Float_Stencil8 (mo_texture_new_d32s8): the texture is its depth half, its stencil the stencil half */
      NmbTexture *zt = i == 1 && a->texture->stencil ? a->texture->stencil : a->texture;
      const uint64_t f = zt->stencil ? 252 : zt->desc.format;
      const uint64_t ztype = zt->desc.type;
      if (mm_zs_format_kind(f) != i + 1 ||
          (ztype != 2 /* MTLTextureType2D */ && !(msaa && ztype == 4 /* 2DMultisample, in the tile buffer */))) {
         MMD_REFUSE("mali-metal: not supported: a texture of format %llu, type %llu as the %s attachment (MM_DEPTH: a 2D "
                    "texture; depth is Depth16Unorm 250, Depth32Float 252 or Depth32Float_Stencil8 260, stencil is "
                    "Stencil8 253 or Depth32Float_Stencil8 260)", (unsigned long long)a->texture->desc.format,
                    (unsigned long long)a->texture->desc.type, zs_name[i]);
         return NULL;
      }
      struct mm_image *img = mo_texture_level_image(zt, a->level);
      if (!img || a->slice || a->depth_plane || a->store > 1 || a->load > 2) {
         MMD_REFUSE("mali-metal: not supported: the %s attachment's level/slice/plane %llu/%llu/%llu, load %llu, store "
                    "%llu (a level it has, slice 0, load, clear or don't care, store or don't care)", zs_name[i],
                    (unsigned long long)a->level, (unsigned long long)a->slice, (unsigned long long)a->depth_plane,
                    (unsigned long long)a->load, (unsigned long long)a->store);
         return NULL;
      }
      struct mm_pass_zs *z = i == 0 ? &pd.depth : &pd.stencil;
      *z = (struct mm_pass_zs){.image = img, .load = (uint32_t)a->load, .store = (uint32_t)a->store};
      if (i == 0) {
         if (!(a->clear[0] >= 0.0 && a->clear[0] <= 1.0)) {
            MMD_REFUSE("mali-metal: not supported: a depth clear value outside 0..1 (%g)", a->clear[0]);
            return NULL;
         }
         z->clear_depth = (float)a->clear[0];
      } else {
         z->clear_stencil = (uint32_t)a->clear[0] & 0xff;
      }
   }
   for (unsigned i = 0; i < MM_MAX_COLORS; i++) {
      const struct NmbPassAttachment *c = &desc->colors[i];
      if (!c->texture)
         continue;
      if (c->texture->desc.type == 0 /* MTLTextureType1D */) {
         MMD_REFUSE("mali-metal: not supported: a 1D texture as colour attachment %u (Metal renders into 2D and "
                    "array textures; a 1D one is for sampling and blits here)", i);
         return NULL;
      }
      if (c->texture->desc.type == 7 /* MTLTextureType3D */) {
         MMD_REFUSE("mali-metal: not supported: a 3D texture as colour attachment %u (a z slice as a target: 3D "
                    "textures are for sampling and blits here)", i);
         return NULL;
      }
      if (mo_texture_owner(c->texture)->desc.type == 5 /* MTLTextureTypeCube */) {
         /* a face as a target needs a 2D view of one array layer, which the pass's image is not */
         MMD_REFUSE("mali-metal: not supported: a cube texture as colour attachment %u (slice %llu: a face as a "
                    "target; cubes are for sampling, replaceRegion and getBytes here)", i,
                    (unsigned long long)c->slice);
         return NULL;
      }
      /* The memory's format must be one v6 renders into (a held one is RGBA16Float): RGB9E5 and RGBX8Snorm are for
       * sampling here, and a pass into one would write a target descriptor of a format the tile buffer has not. */
      struct mmt_pixel_format_info fi;
      const uint64_t memory = mo_texture_format(c->texture);
      if (memory > UINT32_MAX || !mmt_pixel_format((uint32_t)memory, &fi) || !fi.supported || !fi.render_target) {
         MMD_REFUSE("mali-metal: not supported: rendering into MTLPixelFormat %llu on colour attachment %u (%s)",
                    (unsigned long long)c->texture->desc.format, i,
                    fi.reason && fi.reason[0] ? fi.reason : "not a colour render target on Bifrost v6");
         return NULL;
      }
      if (!mo_ycc_target_ok(c->texture, i))
         return NULL;
      /* a 2D array's slice: a 2D view of that layer (mo_texture_slice_image); any other texture's slice 0 */
      struct mm_image *img = mo_texture_slice_image(c->texture, c->level, c->slice);
      /* MM_MSAA, a pass of four samples: MultisampleResolve (2), and StoreAndMultisampleResolve (3) -- its store half
       * has nowhere to go, as the multisampled texture is memoryless (mo_texture_msaa_ok): both are the encoder's
       * resolve, the writeback averaging the tile's four samples into the resolve texture */
      if (!img || c->depth_plane || c->store > (msaa ? 3 : 1) || c->load > 2) {
         MMD_REFUSE("mali-metal: not supported: colour attachment %u's level/slice/plane %llu/%llu/%llu, load %llu, "
                    "store %llu (M2: a level it has, slice 0 or a 2D array's slice, load, clear or don't care, store or "
                    "don't care%s)", i,
                    (unsigned long long)c->level, (unsigned long long)c->slice, (unsigned long long)c->depth_plane,
                    (unsigned long long)c->load, (unsigned long long)c->store,
                    msaa ? "; MM_MSAA: or (store and) multisample resolve" : "");
         return NULL;
      }
      const bool resolves = msaa && c->store >= 2;
      struct mm_image *resolve = NULL;
      if (resolves && c->resolve_texture) {
         NmbTexture *r = c->resolve_texture;
         if (r->desc.type != 2 /* MTLTextureType2D */ || mo_xr_root(r) || mo_texture_format(r) != r->desc.format ||
             c->resolve_slice || !(resolve = mo_texture_level_image(r, c->resolve_level))) {
            MMD_REFUSE("mali-metal: not supported: colour attachment %u resolves into a texture of type %llu format "
                       "%llu, level/slice %llu/%llu (MM_MSAA: a 2D texture's level, slice 0, in its own format: the "
                       "writeback averages into the bytes the texture is; not an extended-range or YCbCr one)", i,
                       (unsigned long long)r->desc.type, (unsigned long long)r->desc.format,
                       (unsigned long long)c->resolve_level, (unsigned long long)c->resolve_slice);
            return NULL;
         }
      }
      pd.colors[i] = (struct mm_pass_color){
         .image = img,
         .load = (uint32_t)c->load,
         .store = resolves ? MM_STORE_RESOLVE : (uint32_t)c->store,
         .resolve = resolve, /* none: the encoder refuses the resolve by name */
         .clear = {(float)c->clear[0], (float)c->clear[1], (float)c->clear[2], (float)c->clear[3]},
      };
   }
   NmbEncoder *e = mo_encoder_take(cb);
   if (!e) {
      MMD_REFUSE("mali-metal: out of memory");
      return NULL;
   }
   if (!(e->pass = mm_pass_begin(cb->queue->device->dev, &pd))) {
      mo_encoder_return(cb, e);
      return NULL;
   }
   for (unsigned i = 0; i < MM_MAX_COLORS; i++) {
      const struct NmbPassAttachment *c = &desc->colors[i];
      if (c->texture && !mo_xr_note(e, c->texture, c->load == 1 /* MTLLoadActionLoad */,
                                    c->store == 1 /* MTLStoreActionStore */, c->store != 1)) {
         mm_pass_destroy(e->pass);
         e->pass = NULL;
         mo_encoder_return(cb, e);
         return NULL;
      }
   }
   /* recycled memory (N13): a target the pass clears (or does not load) and stores whole is written all over by the
    * tile writeback, so nothing is zeroed; one it loads, or stores in part, is zeroed first */
   for (unsigned i = 0; i < MM_MAX_COLORS + 2; i++) {
      const struct NmbPassAttachment *c = i < MM_MAX_COLORS ? &desc->colors[i] : zs_att[i - MM_MAX_COLORS];
      if (!c->texture)
         continue;
      /* a Depth32Float_Stencil8 stencil attachment writes the texture's Stencil8 half */
      const NmbTexture *ct = i == MM_MAX_COLORS + 1 && c->texture->stencil ? c->texture->stencil : c->texture;
      const NmbTexture *o = mo_texture_owner(ct);
      const uint64_t lw = ct->desc.width >> c->level, lh = ct->desc.height >> c->level;
      if (c->load != 1 && c->store == 1 && o->desc.type == 2 && desc->width >= (lw ? lw : 1) &&
          desc->height >= (lh ? lh : 1))
         mo_texture_written(ct, (unsigned)c->level);
      else if (c->load == 1 || c->store == 1)
         mo_texture_fresh(ct, (unsigned)c->level, 1);
      /* MM_MSAA: the resolve texture is written by the writeback, all of it when the pass covers its level */
      if (i < MM_MAX_COLORS && msaa && c->store >= 2 && c->resolve_texture) {
         const NmbTexture *r = c->resolve_texture;
         const uint64_t rw = r->desc.width >> c->resolve_level, rh = r->desc.height >> c->resolve_level;
         if (mo_texture_owner(r)->desc.type == 2 && desc->width >= (rw ? rw : 1) && desc->height >= (rh ? rh : 1))
            mo_texture_written(r, (unsigned)c->resolve_level);
         else
            mo_texture_fresh(r, (unsigned)c->resolve_level, 1);
      }
   }
   const int merge = has_zs || empty ? 0 : mo_pass_merge_mode(); /* one with depth, stencil or nothing is its own */
   if (merge)
      mo_pass_merge_try(cb, e, merge,
                        (uint64_t)(pd.width ? pd.width : desc->colors[0].texture->desc.width >> desc->colors[0].level) *
                           (pd.height ? pd.height : desc->colors[0].texture->desc.height >> desc->colors[0].level));
   cb->open = e;
   return e;
}
