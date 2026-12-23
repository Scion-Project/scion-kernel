/* SPDX-License-Identifier: MIT */
/* What a function samples: its textures' dimensions, and samplers of its own. */
#include "device/device.h"
#include "pipeline/pipeline.h"
#include "mmt_tables.h"

/* The texture slots a function declares texture3d (its AIR resources' type names): their empty slots get the 3D null
 * image. */
static uint32_t
mo_textures_named(const struct mm_air_function *fn, const char *name, const char *name2)
{
   struct mm_air_binding b[96];
   const unsigned n = mm_air_function_bindings(fn, b, sizeof(b) / sizeof(b[0]));
   uint32_t mask = 0;
   for (unsigned i = 0; i < n; i++)
      if (b[i].kind == 1 && b[i].index < MM_MAX_TEXTURES && b[i].type_name &&
          (strstr(b[i].type_name, name) || (name2 && strstr(b[i].type_name, name2))))
         mask |= 1u << b[i].index;
   return mask;
}

uint32_t
mo_textures_3d(const struct mm_air_function *fn)
{
   return mo_textures_named(fn, "texture3d", NULL);
}

/* ... and texturecube (depthcube): their empty slots get the cube null image, a CUBE descriptor as the function's
 * sample instruction has (Bifrost's cube coordinates select a face of the descriptor's six) */
uint32_t
mo_textures_cube(const struct mm_air_function *fn)
{
   return mo_textures_named(fn, "texturecube", "depthcube");
}

/* The function's own samplers, packed as an API sampler would be from the same values (mmd_sampler_new). */
bool
mo_samplers_make(NmbDevice *d, const char *call, const struct mm_air_function *fn, struct mo_samplers *out)
{
   memset(out, 0, sizeof(*out));
   if (!fn)
      return true; /* a built-in function: what it samples, the encoder binds */
   struct mm_own_sampler st[MM_MAX_TEXTURES];
   uint32_t own = 0;
   if (!mm_air_function_samplers(fn, &out->api, &own, st)) {
      mm_set_call(call);
      return false;
   }
   for (unsigned i = 0; i < MM_MAX_TEXTURES; i++) {
      if (!(own & (1u << i)))
         continue;
      struct mmt_sampler_desc packed;
      const struct mm_own_sampler *o = &st[i];
      if (!mmt_sampler_translate(o->min_filter, o->mag_filter, o->mip_filter, o->address[0], o->address[1],
                                 o->address[2], o->compare, o->lod_min, o->lod_max, 0.0f, o->max_anisotropy,
                                 o->border_color, o->normalized, &packed) ||
          !(out->own[i] = mm_sampler_new_packed(d->dev, packed.opaque))) {
         MO_REFUSE(call, "mali-metal: not supported: the function's own sampler %u (filters %u/%u/%u, address "
                   "%u/%u/%u, compare %u, border %u)", i, o->min_filter, o->mag_filter, o->mip_filter, o->address[0],
                   o->address[1], o->address[2], o->compare, o->border_color);
         return false;
      }
   }
   out->filler = mm_sampler_new(d->dev, 0, 0, 0, 0);
   return out->filler != NULL;
}

void
mo_samplers_free(struct mo_samplers *s)
{
   for (unsigned i = 0; i < MM_MAX_TEXTURES; i++)
      mm_sampler_destroy(s->own[i]);
   mm_sampler_destroy(s->filler);
   memset(s, 0, sizeof(*s));
}

/* The samplers a draw or dispatch hands the encoder: the bound ones, the function's own at theirs, the filler at
 * every other index -- one the function never names (Bifrost counts as many samplers as textures), and one it names
 * that the application left unbound (Metal does not ask for a sampler the function does not use; one it does use
 * reads with the filler's nearest-filtered clamp, as a texture slot left empty reads mo_null_image). */
void
mo_samplers_bind(const struct mo_samplers *s, struct mm_sampler *const bound[MM_MAX_TEXTURES],
                 struct mm_sampler *out[MM_MAX_TEXTURES], uint32_t n)
{
   for (uint32_t i = 0; i < n; i++)
      out[i] = s->own[i] ? s->own[i] : bound[i] ? bound[i] : s->filler;
}
