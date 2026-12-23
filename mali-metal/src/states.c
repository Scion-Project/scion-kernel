/* SPDX-License-Identifier: MIT */
/* Metal's formats and state objects as the Mali-G72 has them (native-metal/include/mm_state.h), through the tables of
 * mali-metal/tables. */
#include <string.h>

#include "mm_state.h"
#include "mmt_tables.h"

#include "NativeMetalObjects.h"

bool
mm_format_info(uint64_t mtl_format, struct mm_format *out)
{
   struct mmt_pixel_format_info fi = {0};
   memset(out, 0, sizeof(*out));
   if (mtl_format > UINT32_MAX)
      return false;
   const bool known = mmt_pixel_format((uint32_t)mtl_format, &fi);
   *out = (struct mm_format){
      .supported = known && fi.supported, .reason = fi.reason, .block_w = fi.block_w, .block_h = fi.block_h,
      .bytes_per_block = fi.bytes_per_block, .planes = fi.planes, .texturable = fi.texturable,
      .render_target = fi.render_target, .linear_filter = fi.linear_filter, .srgb = fi.srgb,
      .depth_stencil = fi.depth_stencil, .held_as_rgba16f = fi.held_as_rgba16f,
   };
   return known;
}

bool
mm_sampler_pack(const struct mm_own_sampler *s, uint32_t words[8])
{
   struct mmt_sampler_desc packed;
   if (!mmt_sampler_translate(s->min_filter, s->mag_filter, s->mip_filter, s->address[0], s->address[1], s->address[2],
                              s->compare, s->lod_min, s->lod_max, 0.0f, s->max_anisotropy, s->border_color,
                              s->normalized, &packed))
      return false;
   _Static_assert(sizeof(packed.opaque) == 8 * sizeof(uint32_t), "a sampler is eight words");
   memcpy(words, packed.opaque, sizeof(packed.opaque));
   return true;
}

/* The fixed-function unit's equation, or a blend shader where v6 needs one (MIN/MAX, a constant colour, a target format
 * the tile buffer cannot blend), made with the pipeline. */
bool
mm_blend_pack(uint64_t mtl_format, const struct NmbColorAttachment *c, struct mm_blend_state *out)
{
   struct mmt_pixel_format_info fi;
   struct mmt_blend_result br;
   if (mtl_format > UINT32_MAX || !mmt_pixel_format((uint32_t)mtl_format, &fi) || c->write_mask > 0xf ||
       !mmt_blend_translate(c->blending != 0, (uint32_t)c->rgb_operation, (uint32_t)c->source_rgb,
                            (uint32_t)c->destination_rgb, (uint32_t)c->alpha_operation, (uint32_t)c->source_alpha,
                            (uint32_t)c->destination_alpha, (uint32_t)c->write_mask, fi.blendable_hw, false, &br))
      return false;
   if (br.needs_shader) {
      *out = (struct mm_blend_state){
         .set = true, .shader = true, .color_mask = br.mali_color_mask,
         .metal = {(uint8_t)c->rgb_operation, (uint8_t)c->source_rgb, (uint8_t)c->destination_rgb,
                   (uint8_t)c->alpha_operation, (uint8_t)c->source_alpha, (uint8_t)c->destination_alpha}};
      return true;
   }
   *out = (struct mm_blend_state){.set = true, .equation = br.equation_word, .color_mask = br.mali_color_mask,
                                  .opaque = br.opaque, .load_destination = br.load_destination,
                                  .alpha_zero_nop = br.alpha_zero_nop, .alpha_one_store = br.alpha_one_store};
   return true;
}

/* A side's stencil is off when it is Metal's default (nil): compare Always, every operation Keep. */
static bool
mm_stencil_enabled(const struct NmbStencil *s)
{
   return !(s->compare == 7 && s->failure == 0 && s->depth_failure == 0 && s->pass == 0);
}

/* Checked against Mesa's Panfrost depth/stencil packing (tables). */
bool
mm_depth_stencil_pack(const struct NmbDepthStencilDescriptor *desc, struct mm_depth_stencil *out)
{
   const struct NmbStencil *f = &desc->front, *b = &desc->back;
   struct mmt_depth_stencil_state st;
   bool ok = desc->compare <= 7 && desc->write <= 1;
   const uint64_t v[] = {f->compare, f->failure, f->depth_failure, f->pass, b->compare, b->failure, b->depth_failure, b->pass};
   for (unsigned i = 0; i < 8; i++)
      ok = ok && v[i] <= 7;
   /* Metal's two sides are independent: a nil side is Always/Keep, not the other side's (the table's "side off" is
    * Gallium's one-sided stencil, where the back takes the front's). So with either side on, both go as given. */
   const bool stencil = mm_stencil_enabled(f) || mm_stencil_enabled(b);
   if (!ok || !mmt_depth_stencil_translate((uint32_t)desc->compare, desc->write != 0, stencil,
                                           (uint32_t)f->compare, (uint32_t)f->failure, (uint32_t)f->depth_failure,
                                           (uint32_t)f->pass, (uint8_t)f->read_mask, (uint8_t)f->write_mask,
                                           stencil, (uint32_t)b->compare, (uint32_t)b->failure,
                                           (uint32_t)b->depth_failure, (uint32_t)b->pass, (uint8_t)b->read_mask,
                                           (uint8_t)b->write_mask, 0, 0, 0, false, false, 0 /* clip */, &st))
      return false;
   *out = (struct mm_depth_stencil){
      .multisample_misc = st.multisample_misc, .stencil_mask_misc = st.stencil_mask_misc,
      .stencil_front = st.stencil_front, .stencil_back = st.stencil_back,
   };
   return true;
}
