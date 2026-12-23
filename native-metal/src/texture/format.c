/* SPDX-License-Identifier: MIT */
/* What a pixel format is made of, and which one a texture is held in. */
#include "held/held.h"
#include "mmt_tables.h"

uint32_t
mo_bytes_per_pixel(uint64_t format)
{
   struct mmt_pixel_format_info fi;
   /* the formats mm_pipe_format() takes: uncompressed, one plane, colour, not held as RGBA16F; and with MM_DEPTH=1
    * the one-plane depth and stencil formats (mm_zs_format_kind: Depth16Unorm, Depth32Float, Stencil8) */
   if (format > UINT32_MAX || !mmt_pixel_format((uint32_t)format, &fi) || !fi.supported || fi.block_w != 1 ||
       fi.block_h != 1 || fi.planes != 1 || fi.held_as_rgba16f)
      return 0;
   if (fi.depth_stencil && !(mm_switch_depth() && mm_zs_format_kind(format)))
      return 0;
   return fi.bytes_per_block;
}

/* A texture format's texel block (N11): 1x1 and its bytes for mo_bytes_per_pixel's formats; for a compressed one the
 * encoder samples (mm_texture_pipe_format: 2D ASTC -- Core Animation's snapshots are ASTC 4x4, format 204), its block
 * footprint and bytes (mali-metal/tables' block_w, block_h, bytes_per_block). 0 for any other format. Rows of a
 * compressed texture's memory, and of the CPU's and a buffer's bytes for it, are rows of blocks. */
uint32_t
mo_block(uint64_t format, uint32_t *bw, uint32_t *bh)
{
   *bw = *bh = 1;
   const uint32_t bpp = mo_bytes_per_pixel(format);
   struct mmt_pixel_format_info fi;
   if (bpp || !mm_image_compressed_format(format) || !mmt_pixel_format((uint32_t)format, &fi))
      return bpp;
   *bw = fi.block_w;
   *bh = fi.block_h;
   return fi.bytes_per_block;
}

bool
mo_compressed(uint64_t format)
{
   uint32_t bw, bh;
   return mo_block(format, &bw, &bh) && (bw > 1 || bh > 1);
}

/* A region [x, x + w) x [y, y + h) of a level lw x lh of a texture of format: in whole blocks, but where it reaches the
 * level's right or bottom edge (Metal's rule for compressed regions). Refused by name otherwise. */
bool
mo_block_region(const char *call, uint64_t format, uint64_t x, uint64_t y, uint64_t w, uint64_t h, uint32_t lw,
                uint32_t lh)
{
   uint32_t bw, bh;
   mo_block(format, &bw, &bh);
   if (x % bw || y % bh || (w % bw && x + w != lw) || (h % bh && y + h != lh)) {
      MO_REFUSE(call, "mali-metal: not supported: a region at %llu,%llu of %llux%llu in a level %ux%u of format %llu, "
                "whose blocks are %ux%u (N11: whole blocks, or to the level's edge)", (unsigned long long)x,
                (unsigned long long)y, (unsigned long long)w, (unsigned long long)h, lw, lh,
                (unsigned long long)format, bw, bh);
      return false;
   }
   return true;
}

/* The row pitch of a one-level texture in the driver's memory: its rows of texel blocks at Bifrost's linear row
 * alignment (64 bytes; Mesa's for ASTC on v6 is 16) */
uint64_t
mo_row_pitch(uint64_t format, uint64_t width)
{
   uint32_t bw, bh;
   const uint32_t bb = mo_block(format, &bw, &bh);
   if (!bb || width == 0 || width > 8192) {
      MMD_REFUSE("mali-metal: not supported: linear rows of format %llu", (unsigned long long)format);
      return 0;
   }
   return ((width + bw - 1) / bw * bb + 63) & ~63ull;
}

/* The formats mali-metal holds in another (mali-metal/tables' held_as_rgba16f): the extended-range BGRA10_XR, BGR10_XR
 * and RGB10A8_2P_XR10 families (550-555), which no Mali-G72 format has, held as RGBA16Float in the driver's own
 * memory and as a pipeline's colour format -- what the frontend's SWEET_MTL2_DEXR does to 552-555 before a back end
 * sees them, where metal2vulkan (which holds them raw) accepts all six. A held texture keeps its Metal format in its
 * descriptor; its bytes are RGBA16Float's, not Metal's, so the CPU's access and buffer blits of it refuse by name. */
uint64_t
mo_held_format(uint64_t format)
{
   struct mmt_pixel_format_info fi = {0};
   if (format > UINT32_MAX)
      return format;
   if (mo_ycc_format(format, NULL))
      return 115; /* a two-plane YCbCr texture's shadow (N13: held/ycbcr.h) */
   if (format >= 576 && format <= 579)
      return 115; /* R10Unorm_X6 / RG10Unorm_X12 (N13): a 10-bit code in a 16-bit word's top bits, no G72 format */
   mmt_pixel_format((uint32_t)format, &fi);
   return fi.held_as_rgba16f ? 115 /* MTLPixelFormatRGBA16Float */ : format;
}

/* A pipeline's colour format as mali-metal renders it: what the bridge makes a pipeline for, mali-metal makes one for
 * (Core Animation builds pipelines for formats ahead of any texture of them: N8.2's 550). A held format renders as its
 * texture is held (mo_held_format); the two-plane YCbCr formats (Metal's 500-620, every one the bridge has a pipeline
 * for) as RGBA16Float, the frontend's converted colour (a YCbCr texture is held in an RGBA16Float shadow, N13, so a pass
 * renders into that and the store converts it back into the planes); the bfloat formats as the float32 ones that hold every bfloat value exactly; RGBX8Snorm
 * as RGBA8Snorm, the 8-bit snorm target v6 has; R10Unorm_PACKED / RG10Unorm_PACKED (588/589) as R16Unorm / RG16Unorm:
 * FigMetalTransfer pre-compiles plane-transfer pipelines in them and only needs the pipeline state to exist (a texture
 * of either stays refused by name, so no pass renders into one). */
bool
mo_two_plane_ycbcr(uint64_t format)
{
   static const uint16_t first[] = {500, 502, 505, 520, 525, 540, 564, 580, 591, 608, 615};
   static const uint16_t last[] = {500, 503, 510, 523, 530, 548, 575, 585, 602, 613, 620};
   for (unsigned i = 0; i < sizeof(first) / sizeof(first[0]); i++)
      if (format >= first[i] && format <= last[i])
         return format != 521 && format != 524; /* the one-plane 4:2:2 and 4:4:4 between them */
   return false;
}

uint64_t
mo_pipeline_format(uint64_t format)
{
   if (mo_two_plane_ycbcr(format))
      return 115; /* MTLPixelFormatRGBA16Float */
   switch (format) {
   case 26: return 55;   /* R16Bfloat: R32Float */
   case 66: return 105;  /* RG16Bfloat: RG32Float */
   case 116: return 125; /* RGBA16Bfloat: RGBA32Float */
   case 302: return 72;  /* RGBX8Snorm: RGBA8Snorm */
   case 588: return 20;  /* R10Unorm_PACKED: R16Unorm (FigMetalTransfer's plane-transfer pipelines; no texture of it) */
   case 589: return 60;  /* RG10Unorm_PACKED: RG16Unorm (the same) */
   default: return mo_held_format(format);
   }
}

/* The format of a texture's memory: its own, or the one it is held in */
uint64_t
mo_texture_format(const NmbTexture *t)
{
   return mo_held_format(t->desc.format);
}

bool
mo_texture_held(const NmbTexture *t, const char *call, const char *what)
{
   if (mo_texture_format(t) == t->desc.format)
      return false;
   MO_REFUSE(call, "mali-metal: not supported: %s a texture of format %llu, held as RGBA16Float (its bytes are not "
             "Metal's)", what, (unsigned long long)t->desc.format);
   return true;
}
