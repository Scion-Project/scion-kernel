/* SPDX-License-Identifier: MIT */
/* Render pipelines. */
#include "device/device.h"
#include "texture/texture.h"
#include "pipeline/pipeline.h"
#include "mmt_tables.h"

#define MO_MAX_LINKED 16

/* A stage's linked functions (functions and privateFunctions) as the AIR functions the compile links by name: each
 * a visible function of a library mali-metal read, MM_VISIBLE on. Binary functions and groups (function pointer
 * tables filled at pipeline time) are refused by name. */
static bool
mo_linked(const struct NmbLinkedFunctions *l, const struct mm_air_function **out, uint32_t *count)
{
   *count = 0;
   if (!l->function_count && !l->private_function_count && !l->binary_function_count && !l->group_count)
      return true;
   if (!mm_switch_visible()) {
      MO_REFUSE("render_pipeline_new", "mali-metal: not supported: a render pipeline with linked functions (MM_VISIBLE=1 "
                 "links them)");
      return false;
   }
   if (l->binary_function_count || l->group_count) {
      MO_REFUSE("render_pipeline_new", "mali-metal: not supported: a render pipeline with linked %s",
                l->binary_function_count ? "binary functions" : "function groups");
      return false;
   }
   for (unsigned k = 0; k < 2; k++) {
      NmbFunction *const *fns = k ? l->private_functions : l->functions;
      const uint32_t n = k ? l->private_function_count : l->function_count;
      for (uint32_t i = 0; i < n; i++) {
         const NmbFunction *f = fns[i];
         if (!f || !f->air || mm_air_function_type(f->air) != 5 /* MTLFunctionTypeVisible */) {
            MO_REFUSE("render_pipeline_new", "mali-metal: not supported: a linked function that is not a visible function "
                       "of an AIR library (%s)", f && f->air ? mm_air_function_name(f->air) : "built-in");
            return false;
         }
         if (*count == MO_MAX_LINKED) {
            MO_REFUSE("render_pipeline_new", "mali-metal: not supported: more than %u linked functions", MO_MAX_LINKED);
            return false;
         }
         out[(*count)++] = f->air;
      }
   }
   return true;
}

static NmbRenderPipeline *
mo_render_pipeline(NmbDevice *d, const struct NmbRenderPipelineDescriptor *desc)
{
   if (!desc->vertex || !desc->fragment) {
      MO_REFUSE("render_pipeline_new", "mali-metal: not supported: a render pipeline without a vertex and a fragment function");
      return NULL;
   }
   for (unsigned i = MM_MAX_COLORS; i < 8; i++) {
      if (desc->colors[i].format) {
         MO_REFUSE("render_pipeline_new", "mali-metal: not supported: colour attachment %u (M2: 0..%u)", i, MM_MAX_COLORS - 1);
         return NULL;
      }
   }
   /* MM_DEPTH=1: depth and stencil attachments (off: the refusal below, as before) */
   const bool zs_on = mm_switch_depth();
   const bool has_zs = desc->depth_format || desc->stencil_format;
   bool any_color = false;
   for (unsigned i = 0; i < MM_MAX_COLORS; i++)
      any_color |= desc->colors[i].format != 0;
   /* none at all (no colour, depth or stencil attachment): a pipeline for passes of no attachments, whose fragments
    * write buffers and textures only */
   if (!desc->colors[0].format && !(zs_on && has_zs) && (any_color || has_zs)) {
      MO_REFUSE("render_pipeline_new", "mali-metal: not supported: a render pipeline without colour attachment 0");
      return NULL;
   }
   /* MM_MSAA=1: rasterSampleCount reaches the encoder, which takes 4 and refuses any other count by name (off: the
    * refusal below, as before) */
   const bool msaa_on = mm_switch_msaa();
   if ((has_zs && !zs_on) || (desc->samples > 1 && !msaa_on)) {
      MO_REFUSE("render_pipeline_new", "mali-metal: not supported: this render pipeline (M2: no depth/stencil, one sample)");
      return NULL;
   }
   /* MM_VISIBLE: linked functions, the visible functions a stage calls by name (RenderBox's custom_blend) */
   const struct mm_air_function *vs_linked[MO_MAX_LINKED], *fs_linked[MO_MAX_LINKED];
   uint32_t vs_linked_count = 0, fs_linked_count = 0;
   if (!mo_linked(&desc->vertex_linked, vs_linked, &vs_linked_count) ||
       !mo_linked(&desc->fragment_linked, fs_linked, &fs_linked_count))
      return NULL;
   /* Depth32Float_Stencil8 (260) is its two halves (mo_texture_new_d32s8): Depth32Float for depth, Stencil8 for stencil */
   const uint64_t z_format = desc->depth_format == 260 ? 252 : desc->depth_format;
   const uint64_t s_format = desc->stencil_format == 260 ? 253 : desc->stencil_format;
   if (has_zs && ((z_format && mm_zs_format_kind(z_format) != 1) || (s_format && mm_zs_format_kind(s_format) != 2))) {
      MO_REFUSE("render_pipeline_new", "mali-metal: not supported: a render pipeline with depth attachment format %llu and "
                "stencil attachment format %llu (MM_DEPTH: depth is Depth16Unorm 250, Depth32Float 252 or "
                "Depth32Float_Stencil8 260, stencil is Stencil8 253 or Depth32Float_Stencil8 260; Depth24Unorm_Stencil8 "
                "255 is not taken)",
                (unsigned long long)desc->depth_format, (unsigned long long)desc->stencil_format);
      return NULL;
   }
   if (!desc->colors[0].format) {
      for (unsigned i = 1; i < MM_MAX_COLORS; i++) {
         if (desc->colors[i].format) {
            MO_REFUSE("render_pipeline_new", "mali-metal: not supported: a render pipeline with colour attachment %u and not 0", i);
            return NULL;
         }
      }
   }
   struct mm_pipeline_desc pd = {
      .vs = desc->vertex->kind,
      .fs = desc->fragment->kind,
      .vs_air = desc->vertex->air,
      .fs_air = desc->fragment->air,
      .vs_linked = vs_linked,
      .fs_linked = fs_linked,
      .vs_linked_count = vs_linked_count,
      .fs_linked_count = fs_linked_count,
      .solid_color = {1, 1, 1, 1},
      .conv = desc->fragment->conv,
      .depth_format = z_format,
      .stencil_format = s_format,
      .sample_count = desc->samples > 1 ? (desc->samples > UINT32_MAX ? UINT32_MAX : (uint32_t)desc->samples) : 1,
      .alpha_to_coverage = desc->alpha_to_coverage != 0,
   };
   /* Blending through mali-metal/tables, per attachment: the fixed-function unit's equation, or a blend shader where
    * v6 needs one (MIN/MAX, a constant colour, a target format the tile buffer cannot blend). */
   for (unsigned i = 0; i < MM_MAX_COLORS; i++) {
      const struct NmbColorAttachment *c = &desc->colors[i];
      if (!c->format)
         continue;
      struct mmt_pixel_format_info fi;
      struct mmt_blend_result br;
      const uint64_t format = mo_pipeline_format(c->format);
      if (format > UINT32_MAX || !mmt_pixel_format((uint32_t)format, &fi) || !fi.supported || !fi.render_target) {
         MO_REFUSE("render_pipeline_new", "mali-metal: not supported: colour format %llu on attachment %u (%s)",
                    (unsigned long long)c->format, i, fi.reason ? fi.reason : "not a colour render target");
         return NULL;
      }
      if (c->write_mask > 0xf ||
          !mmt_blend_translate(c->blending != 0, (uint32_t)c->rgb_operation, (uint32_t)c->source_rgb,
                               (uint32_t)c->destination_rgb, (uint32_t)c->alpha_operation, (uint32_t)c->source_alpha,
                               (uint32_t)c->destination_alpha, (uint32_t)c->write_mask, fi.blendable_hw, false, &br)) {
         MO_REFUSE("render_pipeline_new", "mali-metal: a blend state outside Metal's values on attachment %u (operations %llu/%llu, "
                    "factors %llu %llu %llu %llu, mask %llu)", i, (unsigned long long)c->rgb_operation,
                    (unsigned long long)c->alpha_operation, (unsigned long long)c->source_rgb,
                    (unsigned long long)c->destination_rgb, (unsigned long long)c->source_alpha,
                    (unsigned long long)c->destination_alpha, (unsigned long long)c->write_mask);
         return NULL;
      }
      pd.color_formats[i] = format;
      if (br.needs_shader) {
         /* v6's fixed-function unit cannot (br.reason): a blend shader of Metal's equation, made with the pipeline */
         pd.blend[i] = (struct mm_blend_state){
            .set = true, .shader = true, .color_mask = br.mali_color_mask,
            .metal = {(uint8_t)c->rgb_operation, (uint8_t)c->source_rgb, (uint8_t)c->destination_rgb,
                      (uint8_t)c->alpha_operation, (uint8_t)c->source_alpha, (uint8_t)c->destination_alpha}};
         continue;
      }
      pd.blend[i] = (struct mm_blend_state){.set = true, .equation = br.equation_word, .color_mask = br.mali_color_mask,
                                            .opaque = br.opaque, .load_destination = br.load_destination,
                                            .alpha_zero_nop = br.alpha_zero_nop, .alpha_one_store = br.alpha_one_store};
   }
   NmbRenderPipeline *rp = calloc(1, sizeof(*rp));
   if (!rp) {
      MO_REFUSE("render_pipeline_new", "mali-metal: out of memory");
      return NULL;
   }
   /* Metal's vertex buffer indices (0..30) folded onto the encoder's four buffer slots, in first-use order. */
   if (desc->vertex_inputs) {
      for (unsigned i = 0; i < 31; i++) {
         const struct NmbVertexAttribute *a = &desc->attributes[i];
         if (!a->format)
            continue;
         if (i >= 8 || a->buffer >= 31) {
            MO_REFUSE("render_pipeline_new", "mali-metal: not supported: vertex attribute %u on buffer %llu (M0: attributes 0..7)", i,
                       (unsigned long long)a->buffer);
            goto fail;
         }
         const struct NmbVertexLayout *lay = &desc->layouts[a->buffer];
         if (lay->step_function != 1 /* per vertex */ || lay->stride == 0) {
            MO_REFUSE("render_pipeline_new", "mali-metal: not supported: vertex buffer %llu's step function %llu (M0: per vertex)",
                       (unsigned long long)a->buffer, (unsigned long long)lay->step_function);
            goto fail;
         }
         unsigned slot = 0;
         while (slot < rp->slots && rp->slot_buffer[slot] != a->buffer)
            slot++;
         if (slot == rp->slots) {
            if (rp->slots == 4) {
               MO_REFUSE("render_pipeline_new", "mali-metal: not supported: more than four vertex buffers");
               goto fail;
            }
            rp->slot_buffer[rp->slots++] = (uint32_t)a->buffer;
            pd.buffer_stride[slot] = (uint32_t)lay->stride;
         }
         pd.attributes[i] = (struct mm_vertex_attribute){(uint32_t)a->format, (uint32_t)a->offset, slot};
         pd.attribute_count = i + 1 > pd.attribute_count ? i + 1 : pd.attribute_count;
      }
   }
   mm_set_call("render_pipeline_new");
   if (!(rp->p = mm_pipeline_new(d->dev, &pd)))
      goto fail;
   const struct mm_air_function *stage_fn[2] = {desc->vertex->air, desc->fragment->air};
   mm_pipeline_vs_counts(rp->p, &rp->stages[0].tex_count, &rp->stages[0].samp_count);
   mm_pipeline_counts(rp->p, &rp->stages[1].tex_count, &rp->stages[1].samp_count);
   for (unsigned s = 0; s < 2; s++) {
      rp->stages[s].d3 = mo_textures_3d(stage_fn[s]);
      rp->stages[s].cube = mo_textures_cube(stage_fn[s]);
      if (!mo_samplers_make(d, "render_pipeline_new", stage_fn[s], &rp->stages[s].samplers))
         goto fail;
   }
   mm_set_call(NULL);
   return rp;
fail:
   for (unsigned s = 0; s < 2; s++)
      mo_samplers_free(&rp->stages[s].samplers);
   mm_pipeline_destroy(rp->p);
   free(rp);
   return NULL;
}

/* newRenderPipelineStateWithDescriptor: -- timed for nmb_device_work_stats (count, total, longest, failed). */
NmbRenderPipeline *
mmd_render_pipeline_new(NmbDevice *d, const struct NmbRenderPipelineDescriptor *desc)
{
   const double t0 = mo_now();
   NmbRenderPipeline *rp = mo_render_pipeline(d, desc);
   mo_count_pipeline(d, t0, rp != NULL);
   return rp;
}

/* MTLPipelineOptionFailOnBinaryArchiveMiss (0x4) with archives listed: the pipeline is made when everything it needs
 * is in the shader cache (which keeps what Metal's archives would: every compiled function, by content), and missed
 * otherwise -- nil and an error, as Metal's miss, a failure and not a refusal. Metal and metal2vulkan ignore the
 * option when no archive is listed; so does this. N7.1 (10 Dec): CoreAnimation asks each pipeline with 0x4 first and,
 * on a miss, again without it (the journal's pairs); a few (its generic precompiled ones) it asks only with 0x4 and
 * goes on without them. */
bool
mo_archive_lookup_only(const struct NmbPipelineOptions *options)
{
   return options && (options->flags & 4 /* MTLPipelineOptionFailOnBinaryArchiveMiss */) && options->archive_count;
}

void
mo_archive_missed(const char *call, const struct NmbPipelineOptions *options)
{
   char why[256]; /* mm_set_error writes the buffer mm_last_error reads */
   snprintf(why, sizeof(why), "%s", mm_last_error());
   MO_REFUSE(call, "mali-metal: a binary archive miss (pipeline options 0x%llx: not "
             "in the shader cache; %s)", (unsigned long long)options->flags, why);
}

/* newRenderPipelineStateWithDescriptor:options:...: the reflection options ask nothing the ABI returns. */
NmbRenderPipeline *
mmd_render_pipeline_new_with_options(NmbDevice *d, const struct NmbRenderPipelineDescriptor *desc,
                                     const struct NmbPipelineOptions *options)
{
   if (!mo_archive_lookup_only(options))
      return mmd_render_pipeline_new(d, desc);
   mm_set_cache_only(true);
   NmbRenderPipeline *rp = mmd_render_pipeline_new(d, desc);
   const bool missed = mm_cache_only_missed();
   mm_set_cache_only(false);
   if (!rp && missed)
      mo_archive_missed("render_pipeline_new_with_options", options);
   return rp;
}

void
mmd_render_pipeline_release(NmbRenderPipeline *rp)
{
   if (!rp)
      return;
   mm_pipeline_destroy(rp->p);
   for (unsigned s = 0; s < 2; s++)
      mo_samplers_free(&rp->stages[s].samplers);
   free(rp);
}
