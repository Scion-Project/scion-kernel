/* SPDX-License-Identifier: MIT */
/* Textures with memory of their own. */
#include "device/device.h"
#include "held/held.h"
#include "mm_texels.h"

/* Textures: 2D, or 1D (a row: height 1; QuartzCore's lookup tables, N5), one sample, uncompressed one-plane colour
 * formats, linear; levels where the driver allocates the memory (the glass backdrop's 5-level target), one level over a
 * buffer's bytes or an IOSurface. 3D (QuartzCore's colour cubes: fixed_frag_*_cp* sample a texture3d, N7.1) on the
 * driver's own memory only, up to Metal's 2048 a side. Cube (MTLTextureTypeCube: MapKit's snapshot service makes an
 * 8x8 RGBA8 one) on the driver's own memory only, square faces, the levels a 2D texture of the face's size has: Mesa
 * lays it out as six array layers (mm_image_new_cube), which Metal's slices 0..5 address, and v6's TEXTURE samples it
 * as a cube (its six surfaces), so texturecube sampling is the hardware's own. */
/* MM_MSAA=1: a multisampled texture, MTLTextureType2DMultisample (4) of exactly four samples. The Mali-G72 keeps a
 * pixel's samples in the tile buffer, and the encoder's passes of four samples (mm_pass_begin) take only attachments
 * that live there alone and leave through MTLStoreActionMultisampleResolve, the writeback averaging them into a
 * one-sample texture: so the texture is MTLStorageModeMemoryless, one level, one layer, a colour format the tile buffer
 * renders or a depth/stencil one. Four is the only count: v6's sample patterns are 1, 4, 8 and 16, and 8 or more
 * samples of a BGRA8 pixel do not fit a 16x16 tile's colour buffer. A Private or Shared one (SpringBoard's Siri orb
 * asks for a 2DMultisample BGRA8 target) is made the same way, without memory: its samples live in the tile buffer
 * only, so a pass that loads or stores it, a function that samples it and its bytes are refused by name there (the
 * encoder's memoryless checks, mmd_encoder_set_texture, mo_texture_region). Over a buffer or an IOSurface it is
 * refused here. */
static bool
mo_texture_msaa_ok(const struct NmbTextureDescriptor *t, bool own_memory)
{
   uint32_t bw, bh;
   if (t->type != 4 /* MTLTextureType2DMultisample */ || t->samples != 4 || t->levels > 1 ||
       (t->depth && t->depth != 1) || t->array_length > 1 || t->width == 0 || t->height == 0 ||
       mo_compressed(t->format) || !mo_block(t->format, &bw, &bh)) {
      MMD_REFUSE(MM_DRIVER ": not supported: a multisampled texture of type %llu format %llu %llux%llux%llu, %llu levels, "
                 "%llu samples, %llu layers (MM_MSAA: 2DMultisample of 4 samples, one level, one layer, an uncompressed "
                 "format)", (unsigned long long)t->type, (unsigned long long)t->format, (unsigned long long)t->width,
                 (unsigned long long)t->height, (unsigned long long)t->depth, (unsigned long long)t->levels,
                 (unsigned long long)t->samples, (unsigned long long)t->array_length);
      return false;
   }
   if (!own_memory) {
      MMD_REFUSE(MM_DRIVER ": not supported: a multisampled texture (format %llu, 4 samples) over a buffer or an "
                 "IOSurface (MM_MSAA: its samples live in the tile buffer only and leave through a multisample resolve)",
                 (unsigned long long)t->format);
      return false;
   }
   return true;
}

bool
mo_texture_desc_ok(const struct NmbTextureDescriptor *t, bool own_memory)
{
   /* MM_MSAA=1 takes multisampled textures (off: the refusal below, as before) */
   if (mm_switch_msaa() && (t->type == 4 /* MTLTextureType2DMultisample */ || t->samples > 1))
      return mo_texture_msaa_ok(t, own_memory);
   const bool three_d = t->type == 7 /* MTLTextureType3D */;
   const bool cube = t->type == 5 /* MTLTextureTypeCube */;
   /* a 2D array (MTLTextureType2DArray): its slices are Mesa's array layers (mm_image_new_array), on the driver's own
    * memory, up to Metal's 2048 */
   const bool array = t->type == 3 /* MTLTextureType2DArray */;
   if (array && (!own_memory || t->array_length == 0 || t->array_length > 2048 || mo_compressed(t->format))) {
      MMD_REFUSE(MM_DRIVER ": not supported: a 2D array texture of format %llu, %llu slices%s (on the driver's own "
                 "memory, 1..2048 slices, an uncompressed format: Mesa's layout of array layers)",
                 (unsigned long long)t->format, (unsigned long long)t->array_length,
                 own_memory ? "" : ", over a buffer or an IOSurface");
      return false;
   }
   if (cube && (!own_memory || t->width != t->height)) {
      MMD_REFUSE(MM_DRIVER ": not supported: a cube texture of format %llu, %llux%llu faces%s (on the driver's own "
                 "memory, square faces: Mesa's layout of six array layers)", (unsigned long long)t->format,
                 (unsigned long long)t->width, (unsigned long long)t->height,
                 own_memory ? "" : ", over a buffer or an IOSurface");
      return false;
   }
   uint64_t max_levels = 1; /* floor(log2(the largest side)) + 1 */
   uint64_t side = t->width > t->height ? t->width : t->height;
   if (three_d && t->depth > side)
      side = t->depth;
   for (; side > 1; side >>= 1)
      max_levels++;
   uint32_t bw, bh;
   if (mo_compressed(t->format) && (t->type != 2 || !own_memory)) {
      mo_block(t->format, &bw, &bh);
      MMD_REFUSE(MM_DRIVER ": not supported: a compressed texture (format %llu, %ux%u blocks) of type %llu%s (N11: 2D, "
                 "in the driver's own memory)", (unsigned long long)t->format, bw, bh, (unsigned long long)t->type,
                 own_memory ? "" : " over a buffer or an IOSurface");
      return false;
   }
   if (mm_zs_format_kind(t->format) && mo_bytes_per_pixel(t->format) && (t->type != 2 || !own_memory)) {
      MMD_REFUSE(MM_DRIVER ": not supported: a depth or stencil texture (format %llu) of type %llu%s (MM_DEPTH: 2D, in "
                 "the driver's own memory)", (unsigned long long)t->format, (unsigned long long)t->type,
                 own_memory ? "" : " over a buffer or an IOSurface");
      return false;
   }
   if ((t->type != 2 /* MTLTextureType2D */ && t->type != 0 /* MTLTextureType1D */ && !(three_d && own_memory) &&
        !cube && !array) ||
       (t->type == 0 && t->height != 1) || !mo_block(t->format, &bw, &bh) ||
       (t->levels > 1 && (!own_memory || t->levels > max_levels)) || t->samples > 1 ||
       (!three_d && t->depth && t->depth != 1) ||
       (three_d && (t->depth == 0 || t->depth > 2048 || t->width > 2048 || t->height > 2048)) ||
       (t->array_length > 1 && !array) || t->width == 0 || t->height == 0) {
      MMD_REFUSE(MM_DRIVER ": not supported: texture type %llu format %llu %llux%llux%llu, %llu levels, %llu samples "
                 "(M3: 2D or 1D, uncompressed one-plane colour formats, one sample; levels, 3D, cube and 2D array, on "
                 "the driver's own memory; N11: 2D ASTC)",
                 (unsigned long long)t->type, (unsigned long long)t->format, (unsigned long long)t->width,
                 (unsigned long long)t->height, (unsigned long long)t->depth, (unsigned long long)t->levels,
                 (unsigned long long)t->samples);
      return false;
   }
   return true;
}

NmbTexture *
mo_texture_make(NmbDevice *d, const struct NmbTextureDescriptor *desc, NmbBuffer *on, uint64_t base,
                uint64_t row_pitch, struct mm_bo *owned, bool afbc)
{
   NmbTexture *t = calloc(1, sizeof(*t));
   if (!t) {
      MMD_REFUSE(MM_DRIVER ": out of memory");
      return NULL;
   }
   const unsigned levels = desc->levels > 1 ? (unsigned)desc->levels : 1;
   /* levels: Mesa's layout of them (row pitch 0); one level: the row pitch the frontend and the buffer were given */
   t->image = afbc ? mm_image_new_afbc(d->dev, desc->format, (uint32_t)desc->width, (uint32_t)desc->height, levels, base)
              : desc->type == 7 /* MTLTextureType3D */
                 ? mm_image_new_3d(d->dev, desc->format, (uint32_t)desc->width, (uint32_t)desc->height,
                                   (uint32_t)desc->depth, levels, base)
              : desc->type == 5 /* MTLTextureTypeCube: Mesa's layout, its own rows */
                 ? mm_image_new_cube(d->dev, desc->format, (uint32_t)desc->width, levels, base)
              : desc->type == 3 /* MTLTextureType2DArray: Mesa's layout of its slices as layers */
                 ? mm_image_new_array(d->dev, desc->format, (uint32_t)desc->width, (uint32_t)desc->height,
                                      (unsigned)desc->array_length, levels, base)
              : desc->type == 4 && base /* backed MTLTextureType2DMultisample (MM_MSAA): 4 samples in Mesa's layout */
                 ? mm_image_new_msaa(d->dev, desc->format, (uint32_t)desc->width, (uint32_t)desc->height,
                                     (unsigned)desc->samples, base)
                 : mm_image_new_dim(d->dev, desc->format, desc->type == 0 /* MTLTextureType1D */, desc->width,
                                    desc->height, levels, base, levels > 1 ? 0 : row_pitch);
   if (!t->image) {
      free(t);
      return NULL;
   }
   t->device = d;
   t->on = on;
   if (on)
      nm_ref(&on->refs);
   t->base = base;
   t->row_pitch = row_pitch;
   t->refs = 1;
   t->desc = *desc;
   t->desc.samples = desc->type == 4 /* MTLTextureType2DMultisample (MM_MSAA): 4 */ ? desc->samples : 1;
   t->desc.array_length = desc->type == 3 /* MTLTextureType2DArray */ ? desc->array_length : 1;
   if (desc->type != 7)
      t->desc.depth = 1;
   t->desc.levels = levels;
   if (owned)
      t->bo = *owned;
   return t;
}

/* The bytes a texture of this descriptor takes: one level, rows of the linear pitch; levels, Mesa's layout of them */
uint64_t
mo_texture_bytes(NmbDevice *d, const struct NmbTextureDescriptor *desc)
{
   (void)d;
   const uint64_t pitch = mo_row_pitch(desc->format, desc->width);
   uint32_t bw, bh;
   mo_block(desc->format, &bw, &bh);
   if (desc->type == 7 /* MTLTextureType3D */)
      return mm_image_size_3d(desc->format, (uint32_t)desc->width, (uint32_t)desc->height, (uint32_t)desc->depth,
                              desc->levels > 1 ? (unsigned)desc->levels : 1);
   if (desc->type == 5 /* MTLTextureTypeCube: six faces */)
      return mm_image_size_cube(desc->format, (uint32_t)desc->width, desc->levels > 1 ? (unsigned)desc->levels : 1);
   if (desc->type == 3 /* MTLTextureType2DArray: its slices */)
      return mm_image_size_array(desc->format, (uint32_t)desc->width, (uint32_t)desc->height,
                                 (unsigned)desc->array_length, desc->levels > 1 ? (unsigned)desc->levels : 1);
   if (desc->type == 4 /* MTLTextureType2DMultisample */)
      return mm_image_size_msaa(desc->format, (uint32_t)desc->width, (uint32_t)desc->height,
                                (unsigned)desc->samples);
   if (desc->levels > 1 || !mm_image_in_rows(desc->format, 1))
      return mm_image_size(desc->format, (uint32_t)desc->width, (uint32_t)desc->height,
                           desc->levels > 1 ? (unsigned)desc->levels : 1);
   return pitch * ((desc->height + bh - 1) / bh); /* rows of blocks */
}

/* A two-plane YCbCr format (held/ycbcr.h) is made over an IOSurface's planes only: plain creation, a heap's, a linear
 * texture's or one over a buffer answers nil in Metal (and the bridge), so here a refusal by name. */
bool
mo_ycc_elsewhere(const struct NmbTextureDescriptor *desc, const char *call)
{
   if (!desc || !mo_ycc_format(desc->format, NULL))
      return false;
   MO_REFUSE(call, MM_DRIVER ": not supported: a two-plane YCbCr texture (format %llu) but over an IOSurface's planes "
             "(Metal makes it only with newTextureWithDescriptor:iosurface:plane:)", (unsigned long long)desc->format);
   return true;
}

/* MM_DEPTH: Depth32Float_Stencil8 (SpringBoard's, WidgetRenderer's and AegirPoster's depth/stencil targets) is two
 * one-plane images, as Panfrost keeps Z32_FLOAT_S8X24_UINT (its separate stencil): the texture is its Depth32Float
 * half, which a pass's depth attachment writes and a function samples (Metal samples the depth of this format), and it
 * holds a Stencil8 texture of the same size, levels, samples and storage, which the pass's stencil attachment writes
 * and an X32_Stencil8 view reads. Its bytes (replaceRegion, getBytes, blits) are refused by name: the pair is not one
 * memory here (its memory format stays 260, which mo_bytes_per_pixel has not). */
static NmbTexture *
mo_texture_new_d32s8(NmbDevice *d, const struct NmbTextureDescriptor *desc)
{
   struct NmbTextureDescriptor half = *desc;
   half.format = 252; /* MTLPixelFormatDepth32Float */
   NmbTexture *t = mo_texture_new_held(d, &half);
   if (!t)
      return NULL;
   half.format = 253; /* MTLPixelFormatStencil8 */
   t->stencil = mo_texture_new_held(d, &half);
   if (!t->stencil) {
      mmd_texture_release(t);
      return NULL;
   }
   t->desc.format = 260;
   return t;
}

/* newTextureWithDescriptor: in the driver's own memory; a held format (mo_held_format) in the format it is held in */
NmbTexture *
mmd_texture_new(NmbDevice *d, const struct NmbTextureDescriptor *desc)
{
   if (mo_ycc_elsewhere(desc, "texture_new"))
      return NULL;
   if (desc && desc->format >= 576 && desc->format <= 579) {
      MMD_REFUSE(MM_DRIVER ": not supported: a texture of format %llu without memory (Metal makes R10Unorm_X6 and "
                 "RG10Unorm_X12 over an IOSurface's plane or a buffer only)", (unsigned long long)desc->format);
      return NULL;
   }
   if (desc && desc->format == 260 /* MTLPixelFormatDepth32Float_Stencil8 */ && mm_switch_depth())
      return mo_texture_new_d32s8(d, desc);
   if (!desc || mo_held_format(desc->format) == desc->format)
      return mo_texture_new_held(d, desc);
   struct NmbTextureDescriptor held = *desc;
   held.format = mo_held_format(desc->format);
   NmbTexture *t = mo_texture_new_held(d, &held);
   if (t)
      t->desc.format = desc->format;
   return t;
}

void
mmd_texture_release(NmbTexture *t)
{
   if (!t || !nm_unref(&t->refs))
      return;
   mo_name_drop(&t->device->named, &t->device->named.textures, &t->named, (uintptr_t)t, t);
   for (unsigned l = 0; l < sizeof(t->level_view) / sizeof(t->level_view[0]); l++)
      mm_image_destroy(t->level_view[l]);
   if (t->layer_view) {
      for (size_t l = 0; l < (size_t)mm_image_layers(t->image) * t->desc.levels; l++)
         mm_image_destroy(t->layer_view[l]);
      free(t->layer_view);
   }
   if (t->of)
      mmd_texture_release(t->of);
   if (t->keep)
      mmd_texture_release(t->keep);
   if (t->stencil)
      mmd_texture_release(t->stencil);
   mm_image_destroy(t->image);
   mm_image_destroy(t->afbc_old);
   if (!t->of) /* (a view's is the texture's) */
      mmd_buffer_release(t->on);
   mo_xr_free(t->xr); /* behind the buffer: it may lie over pages that go here */
   mo_heap_drop(&t->heap);
   if (t->bo.size)
      mo_bo_put(t->device, &t->bo);
   free(t);
}

/* gpuResourceID: what a program writes into an argument buffer, and a draw finds the texture by */
uint64_t
mm_texture_resource_id(NmbTexture *t)
{
   if (t)
      mo_name_add(&t->device->named, &t->device->named.textures, &t->named, (uintptr_t)t, 1, t, &t->refs);
   return (uintptr_t)t;
}

void
mmd_texture_describe(const NmbTexture *t, struct NmbTextureDescriptor *out)
{
   *out = t->desc;
}

uint64_t
mmd_texture_set_purgeable_state(const NmbTexture *t, uint64_t state)
{
   return t ? mo_purgeable(&((NmbTexture *)t)->purgeable, state) : 0;
}
