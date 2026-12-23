/* SPDX-License-Identifier: MIT */
/* What a render encoder is told between draws. */
#include "encode/encode.h"

bool
mmd_render_set_pipeline(NmbEncoder *e, NmbRenderPipeline *rp)
{
   e->pipeline = rp;
   return true;
}

bool
mmd_render_set_viewport(NmbEncoder *e, const double viewport[6])
{
   memcpy(e->viewport, viewport, sizeof(e->viewport));
   return true;
}

bool
mmd_render_set_scissor(NmbEncoder *e, const uint64_t rect[4])
{
   for (unsigned i = 0; i < 4; i++) {
      if (rect[i] > 16384) {
         MMD_REFUSE("mali-metal: a scissor past 16384");
         return false;
      }
   }
   /* An empty scissor (Metal allows a width or height of 0) passes nothing: the draws until the next scissor are
    * skipped, and the encoder's last real scissor is kept (the encoder's width 0 means "no scissor"). */
   e->scissor_empty = rect[2] == 0 || rect[3] == 0;
   if (!e->scissor_empty)
      for (unsigned i = 0; i < 4; i++)
         e->scissor[i] = (uint32_t)rect[i];
   return true;
}

/* A side's stencil is off when it is Metal's default (nil): compare Always, every operation Keep. */
static bool
mo_stencil_enabled(const struct NmbStencil *s)
{
   return !(s->compare == 7 && s->failure == 0 && s->depth_failure == 0 && s->pass == 0);
}

/* newDepthStencilStateWithDescriptor:, through mali-metal/tables (checked against Mesa's Panfrost depth/stencil
 * packing). Values outside Metal's enums refuse by name. */
NmbDepthStencil *
mmd_depth_stencil_new(NmbDevice *d, const struct NmbDepthStencilDescriptor *desc)
{
   (void)d;
   const struct NmbStencil *f = &desc->front, *b = &desc->back;
   struct mmt_depth_stencil_state st;
   bool ok = desc->compare <= 7 && desc->write <= 1;
   const uint64_t v[] = {f->compare, f->failure, f->depth_failure, f->pass, b->compare, b->failure, b->depth_failure, b->pass};
   for (unsigned i = 0; i < 8; i++)
      ok = ok && v[i] <= 7;
   /* Metal's two sides are independent: a nil side is Always/Keep, not the other side's (the table's "side off" is
    * Gallium's one-sided stencil, where the back takes the front's). So with either side on, both go as given. */
   const bool stencil = mo_stencil_enabled(f) || mo_stencil_enabled(b);
   ok = ok && mmt_depth_stencil_translate((uint32_t)desc->compare, desc->write != 0, stencil,
                                          (uint32_t)f->compare, (uint32_t)f->failure, (uint32_t)f->depth_failure,
                                          (uint32_t)f->pass, (uint8_t)f->read_mask, (uint8_t)f->write_mask,
                                          stencil, (uint32_t)b->compare, (uint32_t)b->failure,
                                          (uint32_t)b->depth_failure, (uint32_t)b->pass, (uint8_t)b->read_mask,
                                          (uint8_t)b->write_mask, 0, 0, 0, false, false, 0 /* clip */, &st);
   if (!ok) {
      MMD_REFUSE("mali-metal: not supported: a depth/stencil state outside Metal's values (compare %llu, write %llu, "
                 "stencil front %llu/%llu/%llu/%llu, back %llu/%llu/%llu/%llu)",
                 (unsigned long long)desc->compare, (unsigned long long)desc->write, (unsigned long long)f->compare,
                 (unsigned long long)f->failure, (unsigned long long)f->depth_failure, (unsigned long long)f->pass,
                 (unsigned long long)b->compare, (unsigned long long)b->failure, (unsigned long long)b->depth_failure,
                 (unsigned long long)b->pass);
      return NULL;
   }
   NmbDepthStencil *ds = calloc(1, sizeof(*ds));
   if (ds)
      ds->st = st;
   return ds;
}

void
mmd_depth_stencil_release(NmbDepthStencil *ds)
{
   free(ds);
}

/* setDepthStencilState: (nil: the default, no test, no writes). Metal applies it only with a depth or stencil
 * attachment; a pass with one refuses at render_encoder_new until mali-metal draws into one, so here it is recorded. */
bool
mmd_render_set_depth_stencil(NmbEncoder *e, NmbDepthStencil *ds)
{
   e->ds_set = ds != NULL;
   if (ds)
      e->ds = ds->st;
   else
      memset(&e->ds, 0, sizeof(e->ds));
   return true;
}

bool
mmd_render_set_stencil_reference(NmbEncoder *e, uint32_t front, uint32_t back)
{
   e->stencil_ref[0] = front & 0xff;
   e->stencil_ref[1] = back & 0xff;
   return true;
}

/* setDepthBias:slopeScale:clamp: acts on depth only: recorded, as the depth/stencil state. */
bool
mmd_render_set_depth_bias(NmbEncoder *e, float bias, float slope_scale, float clamp)
{
   e->depth_bias[0] = bias;
   e->depth_bias[1] = slope_scale;
   e->depth_bias[2] = clamp;
   return true;
}

/* setBlendColorRed:green:blue:alpha:. Only a pipeline with a constant blend factor reads it: on Bifrost v6 through a
 * blend shader, from the fragment function's FAU words 0-3, which each draw fills. */
bool
mmd_render_set_blend_color(NmbEncoder *e, const float color[4])
{
   memcpy(e->blend_color, color, sizeof(e->blend_color));
   return true;
}

/* The private setLineWidth:. Lines draw one pixel wide; 1 is accepted, any other width refuses by name. */
bool
mmd_render_set_line_width(NmbEncoder *e, float width)
{
   (void)e;
   if (width != 1.0f) {
      MMD_REFUSE("mali-metal: not supported: line width %g (lines are drawn 1 pixel wide)", (double)width);
      return false;
   }
   return true;
}

/* setVisibilityResultMode:offset:. Disabled (0) is what a pass without a visibility buffer has; Boolean and
 * Counting need the G72's occlusion counters and a resolve, not written: refused by name. */
bool
mmd_render_set_visibility_mode(NmbEncoder *e, uint64_t mode, uint64_t offset)
{
   (void)e;
   if (mode != 0) {
      MMD_REFUSE("mali-metal: not supported: visibility result mode %llu (offset %llu): occlusion queries",
                 (unsigned long long)mode, (unsigned long long)offset);
      return false;
   }
   return true;
}

/* setCullMode:, setFrontFacingWinding: and setTriangleFillMode:, translated at the draw by mali-metal/tables (culling
 * applies to triangles only). Lines fill has no Bifrost v6 equivalent: refused. */
bool
mmd_render_set_raster(NmbEncoder *e, uint64_t cull_mode, uint64_t winding, uint64_t fill_mode)
{
   struct mmt_draw_state st;
   if (cull_mode > UINT32_MAX || winding > UINT32_MAX || fill_mode > UINT32_MAX ||
       !mmt_draw_state_translate((uint32_t)cull_mode, (uint32_t)winding, (uint32_t)fill_mode, true, &st) ||
       st.fill_unsupported) {
      MMD_REFUSE("mali-metal: not supported: cull mode %llu, winding %llu, fill mode %llu%s%s",
                 (unsigned long long)cull_mode, (unsigned long long)winding, (unsigned long long)fill_mode,
                 st.reason ? ": " : "", st.reason ? st.reason : "");
      return false;
   }
   e->cull_mode = (uint32_t)cull_mode;
   e->winding = (uint32_t)winding;
   e->fill_mode = (uint32_t)fill_mode;
   return true;
}
