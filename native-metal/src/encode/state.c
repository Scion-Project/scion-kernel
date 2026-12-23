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
         MMD_REFUSE(MM_DRIVER ": a scissor past 16384");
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

/* newDepthStencilStateWithDescriptor:. Values outside Metal's enums refuse by name. */
NmbDepthStencil *
mmd_depth_stencil_new(NmbDevice *d, const struct NmbDepthStencilDescriptor *desc)
{
   (void)d;
   const struct NmbStencil *f = &desc->front, *b = &desc->back;
   struct mm_depth_stencil st;
   if (!mm_depth_stencil_pack(desc, &st)) {
      MMD_REFUSE(MM_DRIVER ": not supported: a depth/stencil state outside Metal's values (compare %llu, write %llu, "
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
 * attachment; a pass with one refuses at render_encoder_new until the driver draws into one, so here it is recorded. */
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
      MMD_REFUSE(MM_DRIVER ": not supported: line width %g (lines are drawn 1 pixel wide)", (double)width);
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
      MMD_REFUSE(MM_DRIVER ": not supported: visibility result mode %llu (offset %llu): occlusion queries",
                 (unsigned long long)mode, (unsigned long long)offset);
      return false;
   }
   return true;
}

/* setCullMode:, setFrontFacingWinding: and setTriangleFillMode:, applied at the draw (culling to triangles only). Lines
 * are refused where the GPU fills only (MM_FILL_LINES). */
bool
mmd_render_set_raster(NmbEncoder *e, uint64_t cull_mode, uint64_t winding, uint64_t fill_mode)
{
   const bool known = cull_mode <= MO_CULL_BACK && winding <= MO_WINDING_CCW && fill_mode <= MO_FILL_LINES;
   if (!known || (fill_mode == MO_FILL_LINES && !MM_FILL_LINES)) {
      MMD_REFUSE(MM_DRIVER ": not supported: cull mode %llu, winding %llu, fill mode %llu%s%s",
                 (unsigned long long)cull_mode, (unsigned long long)winding, (unsigned long long)fill_mode,
                 known ? ": " : "", known ? MM_NO_FILL_LINES : "");
      return false;
   }
   e->cull_mode = (uint32_t)cull_mode;
   e->winding = (uint32_t)winding;
   e->fill_mode = (uint32_t)fill_mode;
   return true;
}
