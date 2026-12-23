/* SPDX-License-Identifier: MIT */
/* A level of a texture made from the one above it, by the CPU, in every format that is filtered. */
#include <stdlib.h>

#include "mm_image.h"
#include "mm_private.h"
#include "mmt_tables.h"

#include "util/format/u_format.h"

/* generateMipmapsForTexture: on the CPU, for every colour format Metal lets it filter (and so lets it mipmap): each
 * row of two source rows unpacked to floats by Mesa's util_format (sRGB to linear light, packed and float formats
 * as the GPU's sampler reads them), the 2x2 mean, packed back (clamped and rounded as util_format packs). Pure
 * integer, depth/stencil, compressed and multi-plane formats are not filterable: false. */
bool
mm_mipmap_format_ok(uint64_t mtl_format)
{
   struct mmt_pixel_format_info fi;
   if (mtl_format > UINT32_MAX || !mmt_pixel_format((uint32_t)mtl_format, &fi) || !fi.supported ||
       fi.block_w != 1 || fi.block_h != 1 || fi.planes != 1 || fi.depth_stencil || !fi.linear_filter ||
       !fi.render_target)
      return false;
   const enum pipe_format pf = mm_pipe_format(mtl_format);
   if (pf == PIPE_FORMAT_NONE || util_format_is_pure_integer(pf) || util_format_is_depth_or_stencil(pf) ||
       util_format_is_compressed(pf) || util_format_get_blocksize(pf) != fi.bytes_per_block)
      return false;
   const struct util_format_unpack_description *u = util_format_unpack_description(pf);
   const struct util_format_pack_description *k = util_format_pack_description(pf);
   return u && u->unpack_rgba && k && k->pack_rgba_float;
}

/* Level `to` (dw x dh, pitch dp) from the level above it (sw x sh, pitch sp): the mean of each 2x2 block, a 1-texel
 * edge (an odd or 1 size) clamped, as mo_mipmap_level's 8-bit path. */
bool
mm_mipmap_level_cpu(uint64_t mtl_format, const uint8_t *src, uint32_t sw, uint32_t sh, uint32_t sp, uint8_t *dst,
                    uint32_t dw, uint32_t dh, uint32_t dp)
{
   if (!mm_mipmap_format_ok(mtl_format) || !sw || !sh || !dw || !dh)
      return false;
   const enum pipe_format pf = mm_pipe_format(mtl_format);

   float *r0 = malloc(sizeof(float) * 4 * ((size_t)sw * 2 + dw));
   if (!r0)
      return false;
   float *r1 = r0 + 4 * (size_t)sw, *o = r1 + 4 * (size_t)sw;
   for (uint32_t y = 0; y < dh; y++) {
      const uint32_t y0 = y * 2 < sh ? y * 2 : sh - 1, y1 = y * 2 + 1 < sh ? y * 2 + 1 : y0;
      util_format_unpack_rgba(pf, r0, src + (uint64_t)y0 * sp, sw);
      util_format_unpack_rgba(pf, r1, src + (uint64_t)y1 * sp, sw);
      for (uint32_t x = 0; x < dw; x++) {
         const uint32_t x0 = x * 2 < sw ? x * 2 : sw - 1, x1 = x * 2 + 1 < sw ? x * 2 + 1 : x0;
         for (unsigned c = 0; c < 4; c++)
            o[4 * x + c] = (r0[4 * x0 + c] + r0[4 * x1 + c] + r1[4 * x0 + c] + r1[4 * x1 + c]) * 0.25f;
      }
      util_format_pack_rgba(pf, dst + (uint64_t)y * dp, o, dw);
   }
   free(r0);
   return true;
}
