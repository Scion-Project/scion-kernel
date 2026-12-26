/*
 * Copyright © 2026 Darwin on redwood contributors
 * SPDX-License-Identifier: MIT
 */

/* `constexpr sampler s(filter::bicubic)`: no GPU here has that filter, so the shader does it, out of looks its linear one can take.
 *
 * What it is was measured on Apple's own GPU (an M1, a texture with one bright column, looked at 32 times a texel): Catmull and Rom's
 * curve through the texels, -1/16 9/16 9/16 -1/16 in the middle between two, along x and then along y, every texel fetched as the
 * sampler's address mode says. Metal only allows it with mip_filter::none, and takes level 0 whatever level is asked for.
 *
 * A linear look between texels 1 and 2 of the four is both of them at once, so nine looks are enough for sixteen texels. */

#include "air_private.h"

#include "nir_builder.h"

/* along one side: where the three looks are, in texels, and how much each counts */
struct air_bicubic_side {
   nir_def *at[3], *weight[3];
};

static struct air_bicubic_side
bicubic_side(nir_builder *b, nir_def *x)
{
   nir_def *first = nir_ffloor(b, nir_fadd_imm(b, x, -0.5));    /* the texel left of the place */
   nir_def *f = nir_fsub(b, nir_fadd_imm(b, x, -0.5), first);
   nir_def *f2 = nir_fmul(b, f, f), *f3 = nir_fmul(b, f2, f);
   nir_def *w0 = nir_fmul_imm(b, nir_fsub(b, nir_fmul_imm(b, f2, 2.0), nir_fadd(b, f3, f)), 0.5);
   nir_def *w3 = nir_fmul_imm(b, nir_fsub(b, f3, f2), 0.5);
   nir_def *w2 = nir_fmul_imm(b, nir_fadd(b, nir_fsub(b, nir_fmul_imm(b, f2, 4.0), nir_fmul_imm(b, f3, 3.0)), f), 0.5);
   nir_def *middle = nir_fsub_imm(b, 1.0, nir_fadd(b, w0, w3)); /* 1 to 9/8 */

   return (struct air_bicubic_side) {
      .at = { nir_fadd_imm(b, first, -0.5), nir_fadd(b, nir_fadd_imm(b, first, 0.5), nir_fdiv(b, w2, middle)), nir_fadd_imm(b, first, 2.5) },
      .weight = { w0, middle, w3 },
   };
}

static nir_def *
bicubic_size(nir_builder *b, const nir_tex_instr *tex)
{
   nir_def *size = nir_txs(b, .texture_index = tex->texture_index, .dim = tex->sampler_dim, .is_array = tex->is_array,
                           .dest_type = nir_type_int32, .lod = nir_imm_int(b, 0));

   return nir_i2f32(b, nir_trim_vector(b, size, 2));
}

static nir_def *
bicubic_looks(nir_builder *b, const nir_tex_instr *tex, bool in_texels)
{
   const int coord = nir_tex_instr_src_index(tex, nir_tex_src_coord), offset = nir_tex_instr_src_index(tex, nir_tex_src_offset);
   nir_def *given = tex->src[coord].src.ssa, *size = in_texels ? NULL : bicubic_size(b, tex);
   nir_def *at = nir_trim_vector(b, given, 2), *sum = NULL;
   struct air_bicubic_side side[2];

   at = in_texels ? at : nir_fmul(b, at, size);
   if (offset >= 0)
      at = nir_fadd(b, at, nir_i2f32(b, tex->src[offset].src.ssa));
   for (unsigned i = 0; i < 2; i++)
      side[i] = bicubic_side(b, nir_channel(b, at, i));
   for (unsigned y = 0; y < 3; y++) {
      for (unsigned x = 0; x < 3; x++) {
         nir_def *place = nir_vec2(b, side[0].at[x], side[1].at[y]), *seen;

         place = in_texels ? place : nir_fdiv(b, place, size);
         if (tex->is_array)
            place = nir_vec3(b, nir_channel(b, place, 0), nir_channel(b, place, 1), nir_channel(b, given, 2));
         seen = nir_build_tex(b, nir_texop_txl, .coord = place, .lod = nir_imm_float(b, 0), .texture_index = tex->texture_index,
                              .sampler_index = tex->sampler_index, .dim = tex->sampler_dim, .is_array = tex->is_array, .dest_type = tex->dest_type);
         seen = nir_fmul(b, nir_f2f32(b, seen), nir_fmul(b, side[0].weight[x], side[1].weight[y]));
         sum = sum == NULL ? seen : nir_fadd(b, sum, seen);
      }
   }
   return nir_f2fN(b, sum, tex->def.bit_size);
}

static const struct air_resource *
bicubic_sampler(const struct air_shader_info *info, unsigned index)
{
   for (unsigned i = 0; i < info->num_resources; i++) {
      const struct air_resource *r = &info->resources[i];

      if (r->kind == AIR_RESOURCE_SAMPLER && r->index == index)
         return r->bicubic ? r : NULL;
   }
   return NULL;
}

static bool
bicubic_instr(nir_builder *b, nir_tex_instr *tex, void *with)
{
   struct air_ctx *c = with;
   const struct air_resource *sampler;

   if (tex->op != nir_texop_tex && tex->op != nir_texop_txb && tex->op != nir_texop_txl && tex->op != nir_texop_txd)
      return false;
   if ((sampler = bicubic_sampler(c->info, tex->sampler_index)) == NULL)
      return false;
   if (tex->sampler_dim != GLSL_SAMPLER_DIM_2D || tex->is_shadow || nir_alu_type_get_base_type(tex->dest_type) != nir_type_float) {
      air_error(c, "intrinsic: a sampler with filter::bicubic for a texture that is not 2D, of whole numbers or compared");
      return false;
   }
   b->cursor = nir_before_instr(&tex->instr);
   nir_def_replace(&tex->def, bicubic_looks(b, tex, sampler->sampler.pixel_coord));
   return true;
}

void
air_lower_bicubic(struct air_ctx *c)
{
   bool there = false;

   for (unsigned i = 0; i < c->info->num_resources; i++)
      there |= c->info->resources[i].bicubic;
   if (there)
      nir_shader_tex_pass(c->nir, bicubic_instr, nir_metadata_control_flow, c);
}
