/* SPDX-License-Identifier: MIT */
/* Blit encoders: each operation checked and noted, to be run where it stands between the passes. */
#include "held/held.h"
#include "queue/queue.h"
#include "encode/encode.h"
#include "blit/blit.h"

/* Every blit runs on the CPU, on the command buffer's completion thread, at its place between the passes: after
 * each earlier pass of the command buffer has been waited for, before any later one is submitted. That makes it
 * exact on this tile-based GPU: a pass's colour reaches memory only when its fragment job completes, which the wait
 * already waits for, and nothing of a later pass is in flight. Imported memory (IOSurfaces, no-copy buffers:
 * cacheable pages the Mali does not snoop) is cleaned and invalidated around the copy, as around a pass.
 * The cost is the copy's: memcpy speed for buffers and rows, a box filter per level for mipmaps. That is cheap for
 * the small uploads and levels CoreAnimation blits, and about a millisecond for a full-screen texture; a GPU copy
 * pass is the later step if the phone shows big ones. Textures are 2D, slice 0, as everything else here. */

NmbEncoder *
mmd_blit_encoder_new(NmbCommandBuffer *cb)
{
   if (cb->committed || cb->open) {
      MMD_REFUSE("mali-metal: an encoder on a committed command buffer or beside an open one");
      return NULL;
   }
   NmbEncoder *e = mo_encoder_take(cb);
   if (!e) {
      MMD_REFUSE("mali-metal: out of memory");
      return NULL;
   }
   e->first_blit = cb->nr_blits;
   cb->open = e;
   return e;
}

static bool
mo_blit_add(NmbEncoder *e, const char *call, struct mmd_blit_op op)
{
   NmbCommandBuffer *cb = e ? e->cb : NULL;
   if (!e || e->pass || cb->open != e) {
      MO_REFUSE(call, "mali-metal: a blit outside an open blit encoder");
      return false;
   }
   if (cb->nr_blits == cb->cap_blits) {
      const unsigned cap = cb->cap_blits ? cb->cap_blits * 2 : 8;
      struct mmd_blit_op *n = realloc(cb->blits, cap * sizeof(*n));
      if (!n) {
         MO_REFUSE(call, "mali-metal: out of memory");
         return false;
      }
      cb->blits = n;
      cb->cap_blits = cap;
   }
   op.at = cb->nr_passes;
   op.seq = cb->seq++;
   cb->blits[cb->nr_blits++] = op;
   return true;
}

/* A region [x, x + w) x [y, y + h) of slice 0 of a level; z 0, depth 1 but in a 3D texture, where [z, z + d) */
static bool
mo_blit_region(const char *call, const NmbTexture *t, uint64_t slice, uint64_t level, const uint64_t origin[3],
               const uint64_t size[3])
{
   uint32_t lw = 0, lh = 0, ld = 1, pitch;
   uint64_t off, zs;
   uint32_t bw, bh;
   if (t && mm_image_is_afbc(t->image)) {
      /* a backstop: every blit settles its AFBC textures first (mo_afbc_settle) */
      MO_REFUSE(call, "mali-metal: not supported: a CPU blit with an AFBC private texture");
      return false;
   }
   if (mo_xr_root((NmbTexture *)t)) {
      /* its shadow is filled and drained at pass boundaries only (N11); a blit on the CPU would see neither */
      MO_REFUSE(call, "mali-metal: not supported: a blit with an extended-range texture over a buffer (format %llu)",
                (unsigned long long)t->desc.format);
      return false;
   }
   if (!t || !mo_block(mo_texture_format(t), &bw, &bh) || !mo_texture_cpu(t)) {
      MO_REFUSE(call, "mali-metal: not supported: a blit with a texture that is memoryless or of format %llu",
                t ? (unsigned long long)t->desc.format : 0ull);
      return false;
   }
   if (slice || (t->desc.type != 7 /* MTLTextureType3D */ && (origin[2] || size[2] != 1))) {
      MO_REFUSE(call, "mali-metal: not supported: a blit of slice %llu, z %llu, depth %llu (1D and 2D textures: "
                "slice 0; 3D: z slices of slice 0; a cube: face 0, its other faces by replaceRegion and getBytes)", (unsigned long long)slice, (unsigned long long)origin[2],
                (unsigned long long)size[2]);
      return false;
   }
   if (level < t->desc.levels)
      mm_image_level_3d(t->image, (unsigned)level, &ld, &zs);
   if (!mo_texture_level(t, level, &lw, &lh, &off, &pitch) || origin[0] > lw || size[0] > lw - origin[0] ||
       origin[1] > lh || size[1] > lh - origin[1] || origin[2] > ld || size[2] > ld - origin[2]) {
      MO_REFUSE(call, "mali-metal: a blit region outside level %llu of the texture", (unsigned long long)level);
      return false;
   }
   return mo_block_region(call, t->desc.format, origin[0], origin[1], size[0], size[1], lw, lh);
}

static bool
mo_blit_buffer_range(const char *call, const NmbBuffer *b, uint64_t offset, uint64_t size)
{
   if (!mo_buffer_cpu(b) || offset > b->length || size > b->length - offset) {
      MO_REFUSE(call, "mali-metal: a blit range [%llu, +%llu) outside its buffer", (unsigned long long)offset,
                (unsigned long long)size);
      return false;
   }
   return true;
}

bool
mmd_blit_copy_buffer(NmbEncoder *e, NmbBuffer *source, uint64_t source_offset, NmbBuffer *destination,
                     uint64_t destination_offset, uint64_t size)
{
   if (!mo_blit_buffer_range("blit_copy_buffer", source, source_offset, size) ||
       !mo_blit_buffer_range("blit_copy_buffer", destination, destination_offset, size))
      return false;
   return mo_blit_add(e, "blit_copy_buffer", (struct mmd_blit_op){.kind = MMD_BLIT_COPY_BUFFER, .sb = source,
                      .db = destination, .so = source_offset, .dof = destination_offset, .size = size});
}

bool
mmd_blit_fill_buffer(NmbEncoder *e, NmbBuffer *b, uint64_t start, uint64_t end, uint8_t value)
{
   if (end < start || !mo_blit_buffer_range("blit_fill_buffer", b, start, end - start))
      return false;
   return mo_blit_add(e, "blit_fill_buffer", (struct mmd_blit_op){.kind = MMD_BLIT_FILL, .db = b, .dof = start,
                      .size = end - start, .value = value});
}

bool
mmd_blit_copy_texture(NmbEncoder *e, NmbTexture *source, uint64_t source_slice, uint64_t source_level,
                      const uint64_t source_origin[3], const uint64_t size[3], NmbTexture *destination,
                      uint64_t destination_slice, uint64_t destination_level, const uint64_t destination_origin[3])
{
   const char *call = "blit_copy_texture";
   if (!mo_afbc_settle(call, source) || !mo_afbc_settle(call, destination) || !mo_blit_region(call, source, source_slice, source_level, source_origin, size) ||
       !mo_blit_region(call, destination, destination_slice, destination_level, destination_origin, size))
      return false;
   uint32_t sbw, sbh, dbw, dbh;
   if ((mo_compressed(source->desc.format) || mo_compressed(destination->desc.format)) &&
       source->desc.format != destination->desc.format) {
      MO_REFUSE(call, "mali-metal: not supported: a texture copy between formats %llu and %llu (N11: a compressed "
                "texture copies to and from its own format only, in blocks)", (unsigned long long)source->desc.format,
                (unsigned long long)destination->desc.format);
      return false;
   }
   if (mo_block(mo_texture_format(source), &sbw, &sbh) != mo_block(mo_texture_format(destination), &dbw, &dbh)) {
      MO_REFUSE(call, "mali-metal: a texture copy between formats %llu and %llu of other sizes",
                (unsigned long long)source->desc.format, (unsigned long long)destination->desc.format);
      return false;
   }
   mo_texture_fresh_all(source);
   mo_texture_fresh_all(destination);
   return mo_blit_add(e, call, (struct mmd_blit_op){.kind = MMD_BLIT_COPY_TEXTURE, .st = source, .dt = destination,
                      .sl = source_level, .dl = destination_level, .sx = source_origin[0], .sy = source_origin[1],
                      .dx = destination_origin[0], .dy = destination_origin[1], .w = size[0], .h = size[1],
                      .sz = source_origin[2], .dz = destination_origin[2], .d = size[2]});
}

bool
mmd_blit_buffer_to_texture(NmbEncoder *e, NmbBuffer *source, uint64_t offset, uint64_t bytes_per_row,
                           uint64_t bytes_per_image, const uint64_t size[3], NmbTexture *destination, uint64_t slice,
                           uint64_t level, const uint64_t origin[3])
{
   const char *call = "blit_buffer_to_texture";
   if (!mo_afbc_settle(call, destination) || !mo_blit_region(call, destination, slice, level, origin, size) ||
       mo_texture_held(destination, call, "a buffer's bytes into"))
      return false;
   uint32_t bw, bh;
   const uint64_t bb = mo_block(destination->desc.format, &bw, &bh);
   const uint64_t row = (size[0] + bw - 1) / bw * bb, rows = (size[1] + bh - 1) / bh; /* rows of blocks */
   if (bytes_per_row < row || (size[2] > 1 && bytes_per_image < bytes_per_row * rows) ||
       !mo_blit_buffer_range(call, source, offset,
                             rows && size[2] ? (size[2] - 1) * bytes_per_image + bytes_per_row * (rows - 1) + row : 0))
      return false;
   mo_texture_fresh_all(destination);
   return mo_blit_add(e, call, (struct mmd_blit_op){.kind = MMD_BLIT_BUFFER_TO_TEXTURE, .sb = source, .dt = destination,
                      .so = offset, .bpr = bytes_per_row, .dl = level, .dx = origin[0], .dy = origin[1],
                      .w = size[0], .h = size[1], .dz = origin[2], .d = size[2], .bpi = bytes_per_image});
}

bool
mmd_blit_texture_to_buffer(NmbEncoder *e, NmbTexture *source, uint64_t slice, uint64_t level, const uint64_t origin[3],
                           const uint64_t size[3], NmbBuffer *destination, uint64_t offset, uint64_t bytes_per_row,
                           uint64_t bytes_per_image)
{
   const char *call = "blit_texture_to_buffer";
   if (!mo_afbc_settle(call, source) || !mo_blit_region(call, source, slice, level, origin, size) || mo_texture_held(source, call, "the bytes of"))
      return false;
   uint32_t bw, bh;
   const uint64_t bb = mo_block(source->desc.format, &bw, &bh);
   const uint64_t row = (size[0] + bw - 1) / bw * bb, rows = (size[1] + bh - 1) / bh; /* rows of blocks */
   if (bytes_per_row < row || (size[2] > 1 && bytes_per_image < bytes_per_row * rows) ||
       !mo_blit_buffer_range(call, destination, offset,
                             rows && size[2] ? (size[2] - 1) * bytes_per_image + bytes_per_row * (rows - 1) + row : 0))
      return false;
   mo_texture_fresh_all(source);
   return mo_blit_add(e, call, (struct mmd_blit_op){.kind = MMD_BLIT_TEXTURE_TO_BUFFER, .st = source, .db = destination,
                      .dof = offset, .bpr = bytes_per_row, .sl = level, .sx = origin[0], .sy = origin[1],
                      .w = size[0], .h = size[1], .sz = origin[2], .d = size[2], .bpi = bytes_per_image});
}

/* The formats generateMipmapsForTexture: filters here: every channel an 8-bit normalized one (unorm, or sRGB, which
 * is averaged in linear light, as the GPU's own filtering of it is). */
bool
mo_mipmap_format(uint64_t format, unsigned *channels, bool *srgb)
{
   struct mmt_pixel_format_info fi;
   if (format > UINT32_MAX || !mmt_pixel_format((uint32_t)format, &fi) || !fi.supported || fi.block_w != 1 ||
       fi.planes != 1 || fi.depth_stencil || fi.held_as_rgba16f || !fi.linear_filter)
      return false;
   switch (format) {
   case 10: case 11:                          /* R8Unorm, R8Unorm_sRGB */
      *channels = 1; break;
   case 30: case 31:                          /* RG8Unorm, RG8Unorm_sRGB */
      *channels = 2; break;
   case 70: case 71: case 80: case 81:        /* RGBA8Unorm(_sRGB), BGRA8Unorm(_sRGB) */
      *channels = 4; break;
   default:
      return false;
   }
   *srgb = fi.srgb;
   return fi.bytes_per_block == *channels;
}

bool
mmd_blit_generate_mipmaps(NmbEncoder *e, NmbTexture *t)
{
   unsigned channels;
   bool srgb;
   if (t && !mo_afbc_settle("blit_generate_mipmaps", t))
      return false;
   if (!t || !mo_texture_cpu(t) ||
       (!mo_mipmap_format(mo_texture_format(t), &channels, &srgb) && !mm_mipmap_format_ok(mo_texture_format(t)))) {
      MO_REFUSE("blit_generate_mipmaps", "mali-metal: not supported: generating the mipmaps of %s %llu (filterable "
                "colour formats with memory: not integer, depth/stencil, compressed, planar or memoryless)",
                t && !mo_texture_cpu(t) ? "a memoryless texture of format" : "format",
                t ? (unsigned long long)t->desc.format : 0ull);
      return false;
   }
   if (t->desc.type != 0 && t->desc.type != 2) {
      /* the levels are made for slice 0 (MTLTextureType1D, 2D); an array's, a cube's or a 3D texture's other slices
       * and depths would keep what they held */
      MO_REFUSE("blit_generate_mipmaps", "mali-metal: not supported: generating the mipmaps of a texture of type "
                "%llu (1D and 2D textures)", (unsigned long long)t->desc.type);
      return false;
   }
   mo_texture_fresh_all(t);
   return mo_blit_add(e, "blit_generate_mipmaps", (struct mmd_blit_op){.kind = MMD_BLIT_MIPMAPS, .dt = t});
}
