/* SPDX-License-Identifier: MIT */
/* Textures over memory that is there already: a buffer's or an IOSurface's. */
#include "device/device.h"
#include "held/held.h"

/* A linear texture over a buffer's bytes: an IOSurface's base and row pitch arrive here. An extended-range format
 * (BGR10_XR, BGRA10_XR) keeps the buffer's packed bytes and is held in a shadow (mo_texture_new_xr). */
NmbTexture *
mmd_texture_new_on_buffer(NmbBuffer *b, const struct NmbTextureDescriptor *desc, uint64_t offset,
                          uint64_t bytes_per_row, bool iosurface)
{
   if (mo_ycc_elsewhere(desc, "texture_new_on_buffer"))
      return NULL;
   if (desc && (desc->format == 550 || desc->format == 551)) {
      MMD_REFUSE(MM_DRIVER ": not supported: a two-plane extended-range texture (format %llu) over a buffer or a "
                 "surface without planes (N12: over plane 0 of a two-plane 'b3a8' IOSurface only)",
                 (unsigned long long)desc->format);
      return NULL;
   }
   if (desc && mo_xr_bytes_per_pixel(desc->format))
      return mo_texture_new_xr(b, desc, offset, bytes_per_row, 0, 0);
   if (!mo_texture_desc_ok(desc, false))
      return NULL;
   if (bytes_per_row * desc->height > b->length || offset > b->length - bytes_per_row * desc->height) {
      MMD_REFUSE(MM_DRIVER ": a %llux%llu texture at %llu, %llu bytes a row, past a %llu-byte buffer",
                 (unsigned long long)desc->width, (unsigned long long)desc->height, (unsigned long long)offset,
                 (unsigned long long)bytes_per_row, (unsigned long long)b->length);
      return NULL;
   }
   if (b->bo.imported) {
      pthread_mutex_lock(&b->device->imports_lock);
      if (iosurface)
         b->is_iosurface = true;
      else
         __atomic_store_n(&b->cpu_exposed, true, __ATOMIC_RELEASE);
      pthread_mutex_unlock(&b->device->imports_lock);
   }
   return mo_texture_make(b->device, desc, b, b->bo.gpu + offset, bytes_per_row, NULL, false);
}

/* A four-character code as text, for a refusal ('b3a8'); unprintable bytes as '?' */
const char *
mo_fourcc(uint32_t code, char out[5])
{
   for (unsigned i = 0; i < 4; i++) {
      const char c = (char)(code >> (24 - 8 * i));
      out[i] = c >= 32 && c < 127 ? c : '?';
   }
   out[4] = 0;
   return out;
}

/* newTextureWithDescriptor:iosurface:plane: -- the frontend imports the surface's pages as a no-copy buffer
 * (its base rounded down to a page) and passes the plane's place in it: its offset and bytes a row (and, for a
 * two-plane surface, plane 1's offset and rows, the OSType and the plane index). A texture of a one-plane format over
 * any plane of a planar surface (N12) is that plane's bytes alone: Core Animation samples the planes of a YCbCr
 * surface ('420v', '420f', 'x420', 'xf20') as R8/RG8 (R16/RG16 for the 10-bit ones) textures with its own conversion
 * shaders, and plane 1 of a 'b3a8' as R8; the cache maintenance of a pass covers the plane's rows only. RGB10A8_2P_XR10
 * (550, 551) over plane 0 of a 'b3a8' surface reads both planes (mo_texture_new_xr). A two-plane YCbCr format (500-545,
 * N13: held/ycbcr.h) over plane 0 of a YCbCr or '_RB4' surface reads both planes through an RGBA16Float shadow
 * (mo_texture_new_ycc); the rest of 500-620 is refused by name. */
NmbTexture *
mmd_texture_new_iosurface(NmbBuffer *b, const struct NmbTextureDescriptor *desc, const struct NmbSurfacePlane *sp)
{
   if (!b || !desc || !sp) {
      MMD_REFUSE(MM_DRIVER ": an IOSurface texture without a buffer, a descriptor or a plane");
      return NULL;
   }
   const struct mm_gpu *gpu = b->device->gpu;
   if (b->bo.imported && sp->surface && gpu->ops->bo_surface)
      gpu->ops->bo_surface(gpu->impl, &b->bo, sp->surface);
   char cc[5];
   if (desc->format == 550 || desc->format == 551) {
      if (!sp->has_ycbcr || sp->plane != 0 || sp->pixel_format != 0x62336138 /* 'b3a8' */) {
         MMD_REFUSE(MM_DRIVER ": not supported: a two-plane extended-range texture (format %llu) over plane %llu of an "
                    "IOSurface of OSType '%s'%s (N12: plane 0 of a two-plane 'b3a8' surface)",
                    (unsigned long long)desc->format, (unsigned long long)sp->plane, mo_fourcc(sp->pixel_format, cc),
                    sp->has_ycbcr ? "" : " without a second plane");
         return NULL;
      }
      if (!sp->bytes_per_row || sp->bytes_per_row < desc->width * 4) {
         MMD_REFUSE(MM_DRIVER ": an IOSurface of %llu bytes a row for a %llu-pixel-wide texture",
                    (unsigned long long)sp->bytes_per_row, (unsigned long long)desc->width);
         return NULL;
      }
      return mo_texture_new_xr(b, desc, sp->offset, sp->bytes_per_row, sp->chroma_offset, sp->chroma_bytes_per_row);
   }
   if (mo_ycc_format(desc->format, NULL))
      return mo_texture_new_ycc(b, desc, sp, mo_ycc_matrix(sp->matrix));
   if ((sp->planar || sp->has_ycbcr) && mo_two_plane_ycbcr(desc->format)) {
      MMD_REFUSE(MM_DRIVER ": not supported: a two-plane YCbCr texture (format %llu) over plane %llu of an IOSurface of "
                 "OSType '%s' (N12: a plane as a one-plane format, R8/RG8/R16/RG16)", (unsigned long long)desc->format,
                 (unsigned long long)sp->plane, mo_fourcc(sp->pixel_format, cc));
      return NULL;
   }
   const uint32_t bpp = mo_xr_bytes_per_pixel(desc->format) ? mo_xr_bytes_per_pixel(desc->format)
                                                             : mo_bytes_per_pixel(desc->format);
   if (!sp->bytes_per_row || sp->bytes_per_row < desc->width * bpp) {
      MMD_REFUSE(MM_DRIVER ": an IOSurface of %llu bytes a row for a %llu-pixel-wide texture",
                 (unsigned long long)sp->bytes_per_row, (unsigned long long)desc->width);
      return NULL;
   }
   return mmd_texture_new_on_buffer(b, desc, sp->offset, sp->bytes_per_row, true);
}

/* newLinearTextureWithDescriptor:offset:bytesPerRow:bytesPerImage: (private): a 2D texture over a buffer's bytes, as
 * newTextureWithDescriptor:offset:bytesPerRow:, at the linear alignment the device answers (64 bytes). */
NmbTexture *
mmd_texture_new_linear(NmbBuffer *b, const struct NmbTextureDescriptor *desc, uint64_t offset, uint64_t bytes_per_row,
                       uint64_t bytes_per_image)
{
   if (mo_ycc_elsewhere(desc, "texture_new_linear"))
      return NULL;
   (void)bytes_per_image; /* one slice */
   if (!b || !desc) {
      MMD_REFUSE(MM_DRIVER ": a linear texture without a buffer or a descriptor");
      return NULL;
   }
   if (offset % 64 || bytes_per_row % 64) {
      MMD_REFUSE(MM_DRIVER ": a linear texture at %llu, %llu bytes a row: not at the device's 64-byte alignment",
                 (unsigned long long)offset, (unsigned long long)bytes_per_row);
      return NULL;
   }
   NmbTexture *t = mmd_texture_new_on_buffer(b, desc, offset, bytes_per_row, false);
   if (!t)
      mm_set_call("texture_new_linear");
   return t;
}
