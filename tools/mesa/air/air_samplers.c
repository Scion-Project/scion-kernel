/*
 * Copyright © 2026 Darwin on redwood contributors
 * SPDX-License-Identifier: MIT
 */

/* The samplers a shader declares itself (`constexpr sampler`): what the state word says, and the slot each gets. */

#include "air_private.h"

/* The 64-bit `constexpr sampler` word, field by field (nir_air.h has where the
 * layout comes from and why it took three sources). Bit 63 marks the one-word
 * form; the two-word form of AIR 2.6 carries a LOD bias in the second word's
 * low 16 bits and no module of this corpus uses it, so it is reported rather
 * than decoded.
 */
struct air_sampler_state
air_decode_sampler_state(uint64_t w)
{
#define FIELD(lo, n) ((unsigned)((w >> (lo)) & ((1ull << (n)) - 1)))
   struct air_sampler_state s = {
      .address = { FIELD(0, 3), FIELD(3, 3), FIELD(6, 3) },
      .mag_filter = FIELD(9, 2),
      .min_filter = FIELD(11, 2),
      .mip_filter = FIELD(13, 2),
      .pixel_coord = FIELD(15, 1) != 0,
      .compare_func = FIELD(16, 4),
      .max_anisotropy = FIELD(20, 4) + 1,
      .lod_min = FIELD(24, 16),
      .lod_max = FIELD(40, 16),
      .border_color = FIELD(56, 2),
      .reduction = FIELD(58, 2),
   };
#undef FIELD
   return s;
}

/* the state word of a sampler the shader declares itself */
static bool
inline_sampler_word(const struct air_global *g, uint64_t *word)
{
   const struct air_constant *k = g->init ? air_value_as_constant(g->init) : NULL;
   bool found = !g->init || air_const_uint(g->init, word);

   /* newer AIR (macOS 26's CoreAnimation, home_affordance_base) gives the state as an aggregate: its
    * first integer member is the 64-bit word the older form held alone (a zeroinitializer is all zero) */
   found = found || (k != NULL && k->ckind == AIR_CONST_NULL);
   if (!found && k != NULL && k->ckind == AIR_CONST_DATA && k->num_elems > 0) {
      *word = k->data[0];
      found = true;
   }
   for (unsigned e = 0; !found && k != NULL && k->ckind == AIR_CONST_AGGREGATE && e < k->num_elems; e++)
      found = air_const_uint(k->elems[e], word);
   return found;
}

bool
air_plan_sampler(struct air_ctx *c, const struct air_global *g, const char *name, struct air_global_plan *pl)
{
   /* A sampler the shader declares itself. It needs a real index, not a
    * sentinel: the Adreno's texture instruction holds the sampler in a
    * four-bit field, and ~0u there asserts in ir3's encoder. The index
    * goes after the API's samplers, and the runtime creates the sampler
    * from the state word (docs/air.md section 7.7). Two of the same state
    * are one: every inlined piece of a shader has a global of its own, and
    * RenderBox's shader for everything has 15 of only 5 kinds.
    */
   unsigned next = 0;
   uint64_t word = 0;
   bool there = false;
   struct air_sampler_state state;

   if (!inline_sampler_word(g, &word)) {
      air_error(c, "interface: an inline sampler whose state is not a constant");
      return false;
   }
   for (unsigned k = 0; k < c->info->num_resources && !there; k++) {
      const struct air_resource *r = &c->info->resources[k];

      if (r->kind != AIR_RESOURCE_SAMPLER)
         continue;
      there = r->inline_sampler && r->sampler_state == word;
      next = there ? r->index : MAX2(next, r->index + 1);
   }
   if (pl) {
      pl->class = AIR_PTR_SAMPLER;
      pl->binding = next;
   }
   if (there)
      return true;

   /* the runtime makes a linear sampler, and the shader the rest (air_bicubic.c) */
   state = air_decode_sampler_state(word);
   const bool bicubic = state.mag_filter == AIR_SAMPLER_BICUBIC && state.min_filter == AIR_SAMPLER_BICUBIC;
   if (bicubic)
      state.mag_filter = state.min_filter = AIR_SAMPLER_LINEAR;

   struct air_shader_info *info = c->info;
   info->resources = reralloc(c->mem_ctx, info->resources, struct air_resource,
                              info->num_resources + 1);
   info->resources[info->num_resources++] = (struct air_resource) {
      .kind = AIR_RESOURCE_SAMPLER, .index = next, .read = true,
      .param = ~0u, .name = name,
      .inline_sampler = true, .sampler_state = word,
      .sampler = state, .bicubic = bicubic,
      /* not through air_add_resource, so the "no group" value has to be
       * written here: a zeroed field would read as group 0, and a zeroed
       * argbuf_set as "member 0 of the set at Metal index 0" */
      .raster_order_group = -1,
      .argbuf_set = ~0u, .argbuf_id = ~0u,
   };
   return true;
}
