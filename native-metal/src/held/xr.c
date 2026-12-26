/* SPDX-License-Identifier: MIT */
/* Extended-range textures over a buffer or a surface. */
#include "held/held.h"

/* An XR texture over a buffer: a shadow of RGBA16Float in the driver's own memory, the buffer's packed rows converted
 * into it before the first pass that reads it. */
NmbTexture *
mo_texture_new_xr(NmbBuffer *b, const struct NmbTextureDescriptor *desc, uint64_t offset, uint64_t bytes_per_row,
                  uint64_t alpha_offset, uint64_t alpha_bytes_per_row)
{
   const bool planes = desc->format == 550 || desc->format == 551;
   const uint32_t bpp = mo_xr_bytes_per_pixel(desc->format);
   struct NmbTextureDescriptor held = *desc;
   held.format = mo_held_format(desc->format);
   held.options &= ~0xf0ull; /* the shadow is the driver's memory, whatever storage mode the buffer's texture has */
   if (!mo_texture_desc_ok(&held, false))
      return NULL;
   if (bytes_per_row < desc->width * bpp || bytes_per_row * desc->height > b->length ||
       offset > b->length - bytes_per_row * desc->height || !b->bo.cpu) {
      MMD_REFUSE(MM_DRIVER ": an extended-range %llux%llu texture of format %llu at %llu, %llu bytes a row, outside a "
                 "%llu-byte buffer (or one the CPU cannot read)", (unsigned long long)desc->width,
                 (unsigned long long)desc->height, (unsigned long long)desc->format, (unsigned long long)offset,
                 (unsigned long long)bytes_per_row, (unsigned long long)b->length);
      return NULL;
   }
   /* the alpha plane: its rows wide enough, after the colour plane's last byte (Metal's GPU reads the two planes as
    * two; the bridge refuses one that starts inside plane 0), inside the buffer */
   if (planes && (alpha_bytes_per_row < desc->width || alpha_offset < offset + bytes_per_row * (desc->height - 1) +
                  desc->width * bpp || alpha_bytes_per_row * desc->height > b->length ||
                  alpha_offset > b->length - alpha_bytes_per_row * desc->height)) {
      MMD_REFUSE(MM_DRIVER ": a two-plane extended-range %llux%llu texture (format %llu) whose alpha plane at %llu, "
                 "%llu bytes a row, overlaps its colour plane at %llu or lies outside a %llu-byte buffer",
                 (unsigned long long)desc->width, (unsigned long long)desc->height, (unsigned long long)desc->format,
                 (unsigned long long)alpha_offset, (unsigned long long)alpha_bytes_per_row,
                 (unsigned long long)offset, (unsigned long long)b->length);
      return NULL;
   }
   pthread_once(&mo_xr_tables_once, mo_xr_tables_make);
   struct mo_xr *xr = calloc(1, sizeof(*xr));
   if (xr)
      xr->mirror = malloc(desc->width * (bpp + (planes ? 1 : 0)) * desc->height);
   const bool gpu_converts = mo_conv_on() && mo_conv_plane_ok(b->bo.gpu + offset, bytes_per_row) &&
                             (!planes || mo_conv_plane_ok(b->bo.gpu + alpha_offset, alpha_bytes_per_row));
   NmbTexture *t = xr && xr->mirror ? mo_shadow_new(b->device, &held, xr, gpu_converts) : NULL;
   if (!t) {
      if (!xr || !xr->mirror)
         MMD_REFUSE(MM_DRIVER ": out of memory");
      else
         mm_set_call("texture_new_iosurface");
      mo_xr_free(xr);
      return NULL;
   }
   pthread_mutex_init(&xr->lock, NULL);
   xr->buffer = b;
   nm_ref(&b->refs);
   xr->cpu = (uint8_t *)b->bo.cpu + offset;
   xr->gpu = b->bo.gpu + offset;
   xr->pitch = bytes_per_row;
   xr->bpp = bpp;
   xr->x6 = desc->format >= 576 && desc->format <= 579;
   /* 577 decodes sRGB; 579 reads code / 1023 as 578 does (the bridge's measurement of Metal), and is written as 578 */
   xr->srgb = desc->format == 553 || desc->format == 555 || desc->format == 551 || desc->format == 577;
   if (planes) {
      xr->alpha_cpu = (uint8_t *)b->bo.cpu + alpha_offset;
      xr->alpha_gpu = b->bo.gpu + alpha_offset;
      xr->alpha_pitch = alpha_bytes_per_row;
   }
   t->xr = xr;
   t->stale = 0; /* the shadow is converted in full before a pass reads it */
   t->desc.format = desc->format;
   return t;
}
