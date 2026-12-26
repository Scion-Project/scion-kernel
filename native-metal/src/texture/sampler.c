/* SPDX-License-Identifier: MIT */
/* Samplers. */
#include "device/device.h"
#include "texture/texture.h"
#include "mm_state.h"

/* Filters, mipmaps (nearest or linear between levels, the descriptor's LOD clamps), every address mode with its border
 * colour, compare functions, pixel coordinates. Anisotropy is a ceiling Metal lets a device lower: samplers of the API
 * are isotropic here. lodAverage is a quality hint for the quad's LOD; it is not honoured. */
NmbSampler *
mmd_sampler_new(NmbDevice *d, const struct NmbSamplerDescriptor *desc)
{
   uint32_t words[8];
   if (!desc || desc->min_filter > 1 || desc->mag_filter > 1 || desc->mip_filter > 2 || desc->compare > 7 ||
       !mm_sampler_pack(&(struct mm_own_sampler){
                           .min_filter = (uint32_t)desc->min_filter, .mag_filter = (uint32_t)desc->mag_filter,
                           .mip_filter = (uint32_t)desc->mip_filter,
                           .address = {(uint32_t)desc->s_address, (uint32_t)desc->t_address, (uint32_t)desc->r_address},
                           .compare = (uint32_t)desc->compare, .max_anisotropy = 1,
                           .border_color = (uint32_t)desc->border_color, .lod_min = desc->lod_min,
                           .lod_max = desc->lod_max, .normalized = desc->normalized != 0}, words)) {
      MMD_REFUSE(MM_DRIVER ": not supported: this sampler (filters %llu/%llu, mip filter %llu, address %llu/%llu/%llu, "
                 "compare %llu, border colour %llu)", desc ? (unsigned long long)desc->min_filter : 0,
                 desc ? (unsigned long long)desc->mag_filter : 0, desc ? (unsigned long long)desc->mip_filter : 0,
                 desc ? (unsigned long long)desc->s_address : 0, desc ? (unsigned long long)desc->t_address : 0,
                 desc ? (unsigned long long)desc->r_address : 0, desc ? (unsigned long long)desc->compare : 0,
                 desc ? (unsigned long long)desc->border_color : 0);
      return NULL;
   }
   NmbSampler *s = calloc(1, sizeof(*s));
   if (!s || !(s->s = mm_sampler_new_packed(d->dev, words))) {
      free(s);
      return NULL;
   }
   s->device = d;
   s->refs = 1;
   return s;
}

/* gpuResourceID, as a texture's */
uint64_t
mm_sampler_resource_id(NmbSampler *s)
{
   if (s)
      mo_name_add(&s->device->named, &s->device->named.samplers, &s->named, (uintptr_t)s, 1, s, &s->refs);
   return (uintptr_t)s;
}

void
mmd_sampler_release(NmbSampler *s)
{
   if (!s || !nm_unref(&s->refs))
      return;
   mo_name_drop(&s->device->named, &s->device->named.samplers, &s->named, (uintptr_t)s, s);
   mm_sampler_destroy(s->s);
   free(s);
}
