/* SPDX-License-Identifier: MIT */
/* Samplers. */
#include "device/device.h"
#include "texture/texture.h"
#include "mmt_tables.h"

/* A sampler through mali-metal/tables (mmt_sampler_translate): filters, mipmaps (nearest or linear between levels,
 * the descriptor's LOD clamps), every address mode with its border colour, compare functions, pixel coordinates.
 * Anisotropy is a ceiling Metal lets a device lower: this G72 (r0p1) is below the revision Mesa's model gives
 * anisotropic filtering (min_rev_anisotropic r0p3), so it samples isotropically, as Panfrost does there.
 * lodAverage is a quality hint for the quad's LOD; it is not honoured. */
NmbSampler *
mmd_sampler_new(NmbDevice *d, const struct NmbSamplerDescriptor *desc)
{
   struct mmt_sampler_desc packed;
   if (!desc || desc->min_filter > 1 || desc->mag_filter > 1 || desc->mip_filter > 2 || desc->compare > 7 ||
       !mmt_sampler_translate((uint32_t)desc->min_filter, (uint32_t)desc->mag_filter, (uint32_t)desc->mip_filter,
                              (uint32_t)desc->s_address, (uint32_t)desc->t_address, (uint32_t)desc->r_address,
                              (uint32_t)desc->compare, desc->lod_min, desc->lod_max, 0.0f, 1,
                              (uint32_t)desc->border_color, desc->normalized != 0, &packed)) {
      MMD_REFUSE("mali-metal: not supported: this sampler (filters %llu/%llu, mip filter %llu, address %llu/%llu/%llu, "
                 "compare %llu, border colour %llu)", desc ? (unsigned long long)desc->min_filter : 0,
                 desc ? (unsigned long long)desc->mag_filter : 0, desc ? (unsigned long long)desc->mip_filter : 0,
                 desc ? (unsigned long long)desc->s_address : 0, desc ? (unsigned long long)desc->t_address : 0,
                 desc ? (unsigned long long)desc->r_address : 0, desc ? (unsigned long long)desc->compare : 0,
                 desc ? (unsigned long long)desc->border_color : 0);
      return NULL;
   }
   NmbSampler *s = calloc(1, sizeof(*s));
   if (!s || !(s->s = mm_sampler_new_packed(d->dev, packed.opaque))) {
      free(s);
      return NULL;
   }
   return s;
}

void
mmd_sampler_release(NmbSampler *s)
{
   if (!s)
      return;
   mm_sampler_destroy(s->s);
   free(s);
}
