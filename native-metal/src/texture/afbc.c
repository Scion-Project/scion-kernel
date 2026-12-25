/* SPDX-License-Identifier: MIT */
/* Render targets the GPU keeps compressed. */
#include "device/device.h"
#include "held/held.h"

/* AFBC (PR 533), on by default: a GPU-only private 2D render target of one level is AFBC (16x16 sparse, YTR for RGB)
 * on Bifrost v6 unless MM_AFBC=0 is in the process's environment (read at each creation, so a test may switch it).
 * What it does is counted (mm_objects_afbc_stats): made, demoted (to linear before a CPU blit, never drawn), refused
 * (a CPU blit on one the GPU already used). */
uint64_t mo_afbc_made, mo_afbc_demoted, mo_afbc_refused, mo_afbc_zeroed, mo_afbc_zeroed_bytes, mo_afbc_unmapped;

/* MM_AFBC_ZERO (GPU fault 1215), on unless MM_AFBC_ZERO=0: an AFBC texture's headers are zeroed when it is made. Its
 * memory comes from the resource cache with whatever the last owner left in it, and a header of old bytes sends the
 * GPU's texture reads and tile preloads to body offsets anywhere in the address space -- the WidgetRenderer and
 * backboardd read faults (AS_FAULTSTATUS 0x...c1/c2/c3). Read at each creation, so a test may switch it. */
bool
mo_afbc_zero_on(void)
{
   return mm_env_uint("MM_AFBC_ZERO", 1, 1) != 0;
}

static bool
mo_afbc_on(void)
{
   return mm_env_uint("MM_AFBC", 1, 1) != 0;
}

/* said with the first one made, so a GPU without AFBC says nothing */
static void
mo_afbc_say(void)
{
   static int logged;
   if (!__atomic_exchange_n(&logged, 1, __ATOMIC_RELAXED))
      mm_log(MM_DRIVER ": AFBC on (the default; MM_AFBC=0 turns it off): one-level private 2D render targets are AFBC 16x16 sparse");
}

void
mm_objects_afbc_stats(struct mm_afbc_stats *s)
{
   s->made = __atomic_load_n(&mo_afbc_made, __ATOMIC_RELAXED);
   s->demoted = __atomic_load_n(&mo_afbc_demoted, __ATOMIC_RELAXED);
   s->refused = __atomic_load_n(&mo_afbc_refused, __ATOMIC_RELAXED);
   s->zeroed = __atomic_load_n(&mo_afbc_zeroed, __ATOMIC_RELAXED);
   s->zeroed_bytes = __atomic_load_n(&mo_afbc_zeroed_bytes, __ATOMIC_RELAXED);
   s->unmapped = __atomic_load_n(&mo_afbc_unmapped, __ATOMIC_RELAXED);
}

bool
mm_objects_texture_is_afbc(const struct NmbTexture *t)
{
   return t && mm_image_is_afbc(t->image);
}

const struct mm_image *
mm_objects_texture_image(const struct NmbTexture *t)
{
   return t ? t->image : NULL;
}

bool
mo_texture_use_afbc(const struct NmbTextureDescriptor *desc)
{
   if (!mo_afbc_on())
      return false;
   if (desc->type != 2 /* MTLTextureType2D */)
      return false;
   if (((desc->options >> 4) & 0xf) != 2 /* MTLStorageModePrivate */)
      return false;
   if (!(desc->usage & 4 /* MTLTextureUsageRenderTarget */))
      return false;
   if (desc->usage & (2 /* MTLTextureUsageShaderWrite */ | 0x10 /* MTLTextureUsagePixelFormatView */))
      return false;
   if (desc->samples > 1 || desc->array_length > 1)
      return false;
   /* one level only: mipmaps are made on the CPU (mo_blit_run), which cannot read or write AFBC */
   if (desc->levels > 1)
      return false;
   /* a held format (XR, held as RGBA16Float) or a YCbCr one: their conversions read and write the bytes linearly */
   if (mo_held_format(desc->format) != desc->format || mo_ycc_format(desc->format, NULL))
      return false;
   if (mm_image_afbc_modifier(desc->format, (uint32_t)desc->width, (uint32_t)desc->height, 1) == 0)
      return false;
   mo_afbc_say();
   return true;
}

/* Before a CPU blit with t: an AFBC texture the GPU has not used yet (no attachment, binding or view of it) is
 * demoted in place to the linear layout (its memory was sized for both, mo_texture_new_held), as zeroed memory in
 * either layout is a texture of zeroes; one already used is refused (counted). Blits on the GPU (#559's pass
 * machinery) would keep it AFBC; until then this keeps every blit's bytes right. */
bool
mo_afbc_settle(const char *call, NmbTexture *t)
{
   if (!t || !mm_image_is_afbc(t->image))
      return true;
   if (__atomic_load_n(&t->afbc_used, __ATOMIC_RELAXED) || t->of || nm_refs(&t->refs) != 1 || t->afbc_old) {
      __atomic_add_fetch(&mo_afbc_refused, 1, __ATOMIC_RELAXED);
      MO_REFUSE(call, MM_DRIVER ": not supported: a CPU blit with an AFBC private texture the GPU has used "
                "(AFBC is on by default; MM_AFBC=0 makes such textures linear)");
      return false;
   }
   const uint64_t pitch = mo_row_pitch(t->desc.format, t->desc.width);
   struct mm_image *lin = mm_image_new_dim(t->device->dev, t->desc.format, false, t->desc.width, t->desc.height, 1,
                                           t->base, (uint32_t)pitch);
   if (!lin) {
      mm_set_call(call);
      return false;
   }
   if (t->swizzle && !mm_image_swizzle(lin, t->swizzle)) {
      mm_set_call(call);
      mm_image_destroy(lin);
      return false;
   }
   t->afbc_old = t->image;
   t->image = lin;
   t->row_pitch = pitch;
   __atomic_add_fetch(&mo_afbc_demoted, 1, __ATOMIC_RELAXED);
   return true;
}
