/* SPDX-License-Identifier: MIT */
/*
 * mmtest sweep W H: the phone test of three things stock iOS applications asked for on 20 Dec and the driver refused:
 *
 *   own16    a function's own (constexpr) sampler numbered past sixteen API samplers: index 16 (RenderBox's
 *            uber_fragment). mm_c16_fs adds texture 0 read with its own sampler (linear, clamp) and texture 1 read
 *            with API sampler 15 (bound: nearest).
 *   bicubic  filter::bicubic in a function's own sampler, taken as linear (cameracaptured). mm_cbic_fs: texture 0 with
 *            its own sampler, texture 1 with API sampler 0 (nearest).
 *   nofs     a render pipeline with no fragment function, the depth-only pipeline (widget snapshots, Setup; MM_DEPTH):
 *            it writes depth over the left half and no colour; a red draw behind it then shows on the right half only.
 *
 * The two textures are 2x1: (black, red) and (black, green). Over a full-target rectangle the linear sampler gives a
 * red ramp between the texel centres (u in [1/4, 3/4]) and the nearest one a green step at W/2 -- so a sampler table
 * that does not reach the function's sampler, or the wrong sampler at an index, shows as a wrong picture.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mali_metal.h"
#include "mm_tri_air.h"
#include "mmd_abi.h"

int mmtest_sweep(NmbDevice *dev, NmbQueue *q, uint32_t w, uint32_t h, bool fake);

static int
sweep_run(NmbCommandBuffer *cb)
{
   if (!mmd_command_buffer_commit(cb) || mmd_command_buffer_wait(cb, 5000) != 0) {
      fprintf(stderr, "mali-metal: commit: %s\n", mmd_last_error());
      return 1;
   }
   if (mmd_command_buffer_status(cb) != 4) {
      char err[256];
      mmd_command_buffer_error(cb, err, sizeof(err));
      fprintf(stderr, "mali-metal: the command buffer failed (status %llu): %s\n",
              (unsigned long long)mmd_command_buffer_status(cb), err);
      return 1;
   }
   return 0;
}

static NmbRenderPipeline *
sweep_pipeline(NmbDevice *dev, NmbFunction *vs, NmbFunction *fs, uint64_t z)
{
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = 80, .write_mask = 0xf};
   rpd->vertex_inputs = 1;
   rpd->attributes[0] = (struct NmbVertexAttribute){29, 0, 0};
   rpd->attributes[1] = (struct NmbVertexAttribute){29, 8, 0};
   rpd->layouts[0] = (struct NmbVertexLayout){16, 1, 1};
   rpd->depth_format = z;
   NmbRenderPipeline *p = mmd_render_pipeline_new(dev, rpd);
   free(rpd);
   return p;
}

/* The ramp-and-step picture: how many pixels are not it (red within 3 of the linear ramp, green the step, blue 0). */
static unsigned
sweep_ramp_bad(const uint32_t *got, uint32_t w, uint32_t h, unsigned *mid)
{
   unsigned bad = 0;
   *mid = 0;
   for (uint32_t y = 0; y < h; y++)
      for (uint32_t x = 0; x < w; x++) {
         const uint32_t px = got[y * w + x];
         const int r = (px >> 16) & 0xff, g = (px >> 8) & 0xff, b = px & 0xff;
         float t = (((float)x + 0.5f) / (float)w - 0.25f) * 2.0f;
         t = t < 0 ? 0 : t > 1 ? 1 : t;
         const int want_r = (int)(t * 255.0f + 0.5f), want_g = x < w / 2 ? 0 : 255;
         bad += abs(r - want_r) > 3 || g != want_g || b != 0;
         *mid += r > 16 && r < 239;
      }
   return bad;
}

int
mmtest_sweep(NmbDevice *dev, NmbQueue *q, uint32_t w, uint32_t h, bool fake)
{
   int rc = 1, faults = 0;
   printf("mali-metal: mmtest sweep %ux%u (MM_DEPTH %s)\n", w, h, mm_switch_depth() ? "on" : "off");
   if (w % 4 || w < 16) {
      fprintf(stderr, "mali-metal: sweep: W a multiple of 4, 16 or more, please\n");
      return 2;
   }
   const char *nothing = fake ? " (fake GPU: nothing executes)" : "";
   struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = w, .height = h, .levels = 1, .samples = 1, .usage = 5};
   NmbTexture *c = mmd_texture_new(dev, &td);
   td = (struct NmbTextureDescriptor){.type = 2, .format = 70, .width = 2, .height = 1, .levels = 1, .samples = 1};
   NmbTexture *tr = mmd_texture_new(dev, &td), *tg = mmd_texture_new(dev, &td);
   td.width = td.height = 4;
   NmbTexture *white = mmd_texture_new(dev, &td);
   struct NmbSamplerDescriptor sd = {.min_filter = 0, .mag_filter = 0, .normalized = 1, .lod_max = 1000};
   NmbSampler *nearest = mmd_sampler_new(dev, &sd);
   NmbLibrary *lv = mmd_library_new(dev, mm_tint_vs_bc, mm_tint_vs_bc_size, true);
   NmbLibrary *l16 = mmd_library_new(dev, mm_c16_fs_bc, mm_c16_fs_bc_size, true);
   NmbLibrary *lbic = mmd_library_new(dev, mm_cbic_fs_bc, mm_cbic_fs_bc_size, true);
   NmbLibrary *lt = mmd_library_new(dev, mm_tint_fs_bc, mm_tint_fs_bc_size, true);
   NmbFunction *vs = lv ? mmd_function_new(lv, "mm_tint_vs") : NULL;
   NmbFunction *f16 = l16 ? mmd_function_new(l16, "mm_c16_fs") : NULL;
   NmbFunction *fbic = lbic ? mmd_function_new(lbic, "mm_cbic_fs") : NULL;
   NmbFunction *ftint = lt ? mmd_function_new(lt, "mm_tint_fs") : NULL;
   /* rectangles as strips of (position, uv): 0 the target, 1 its left half */
   float verts[2 * 16];
   for (unsigned i = 0; i < 2; i++)
      for (unsigned k = 0; k < 4; k++) {
         const float px = k & 1 ? (i ? (float)(w / 2) : (float)w) : 0, py = k & 2 ? (float)h : 0;
         float *v = &verts[i * 16 + k * 4];
         v[0] = 2.0f * px / (float)w - 1.0f;
         v[1] = 1.0f - 2.0f * py / (float)h;
         v[2] = px / (float)w;
         v[3] = py / (float)h;
      }
   NmbBuffer *vbo = mmd_buffer_new(dev, sizeof(verts), 0, verts);
   const size_t px_count = (size_t)w * h;
   uint32_t *got = malloc(px_count * 4);
   const uint64_t all[6] = {0, 0, 0, w, h, 1}, r2[6] = {0, 0, 0, 2, 1, 1}, r4[6] = {0, 0, 0, 4, 4, 1};
   const uint8_t red[8] = {0, 0, 0, 255, 255, 0, 0, 255}, green[8] = {0, 0, 0, 0, 0, 255, 0, 0};
   uint8_t ones[64];
   memset(ones, 0xff, sizeof(ones));
   static const float zero[2];
   const double vp[6] = {0, 0, w, h, 0, 1};
   if (!c || !tr || !tg || !white || !nearest || !vs || !ftint || !vbo || !got ||
       !mmd_texture_replace(tr, r2, 0, 0, red, 8, 0, 8) || !mmd_texture_replace(tg, r2, 0, 0, green, 8, 0, 8) ||
       !mmd_texture_replace(white, r4, 0, 0, ones, 16, 0, 64)) {
      fprintf(stderr, "mali-metal: sweep: setup: %s\n", mmd_last_error());
      goto out;
   }

   /* own16 and bicubic */
   const struct {
      const char *name;
      NmbFunction *fs;
      uint32_t api_sampler;
   } cases[2] = {{"own16", f16, 15}, {"bicubic", fbic, 0}};
   for (unsigned i = 0; i < 2; i++) {
      NmbRenderPipeline *p = cases[i].fs ? sweep_pipeline(dev, vs, cases[i].fs, 0) : NULL;
      if (!p) {
         printf("mali-metal: mmtest sweep %s: the pipeline is refused: %s: FAIL\n", cases[i].name, mmd_last_error());
         faults = 1;
         continue;
      }
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      struct NmbRenderPassDescriptor *pass = calloc(1, sizeof(*pass));
      pass->width = w;
      pass->height = h;
      pass->colors[0] = (struct NmbPassAttachment){.texture = c, .load = 2, .store = 1, .clear = {0, 0, 1, 1}};
      NmbEncoder *enc = mmd_render_encoder_new(cb, pass);
      int f = !(enc && mmd_render_set_pipeline(enc, p) && mmd_encoder_set_buffer(enc, 1, vbo, 0, 0) &&
                mmd_encoder_set_bytes(enc, 1, zero, sizeof(zero), 1) && mmd_encoder_set_texture(enc, 2, tr, 0) &&
                mmd_encoder_set_texture(enc, 2, tg, 1) && mmd_encoder_set_sampler(enc, 2, nearest, cases[i].api_sampler) &&
                mmd_render_set_viewport(enc, vp) && mmd_render_draw(enc, 4, 0, 4, 1, 0) && mmd_encoder_end(enc));
      if (f)
         fprintf(stderr, "mali-metal: sweep: %s: %s\n", cases[i].name, mmd_last_error());
      else
         f = sweep_run(cb);
      mmd_command_buffer_release(cb);
      free(pass);
      memset(got, 0x5a, px_count * 4);
      if (!mmd_texture_get_bytes(c, got, w * 4, px_count * 4, px_count * 4, all, 0, 0))
         f = 1;
      unsigned mid = 0;
      const unsigned bad = sweep_ramp_bad(got, w, h, &mid);
      const bool ok = !f && (fake || (bad == 0 && mid > 0));
      printf("mali-metal: mmtest sweep %s: %u of %zu pixels differ from the ramp (linear, the function's own sampler) and "
             "step (nearest, API sampler %u); %u ramp pixels; row 0 at W/8 %08x 3W/8 %08x 5W/8 %08x 7W/8 %08x: %s%s\n",
             cases[i].name, bad, px_count, cases[i].api_sampler, mid, got[w / 8], got[3 * w / 8], got[5 * w / 8],
             got[7 * w / 8], ok ? "PASS" : "FAIL", nothing);
      faults |= !ok;
      mmd_render_pipeline_release(p);
   }

   /* nofs */
   if (!mm_switch_depth()) {
      printf("mali-metal: mmtest sweep nofs: skipped (MM_DEPTH is off)\n");
   } else {
      td = (struct NmbTextureDescriptor){.type = 2, .format = 252, .width = w, .height = h, .levels = 1, .samples = 1,
                                         .usage = 5};
      NmbTexture *z = mmd_texture_new(dev, &td);
      NmbRenderPipeline *pn = z ? sweep_pipeline(dev, vs, NULL, 252) : NULL;
      NmbRenderPipeline *pt = z ? sweep_pipeline(dev, vs, ftint, 252) : NULL;
      const struct NmbStencil nil = {.compare = 7, .read_mask = 0xff, .write_mask = 0xff};
      const struct NmbDepthStencilDescriptor dw = {.compare = 1, .write = 1, .front = nil, .back = nil};
      const struct NmbDepthStencilDescriptor dt = {.compare = 1, .write = 0, .front = nil, .back = nil};
      NmbDepthStencil *dsw = mmd_depth_stencil_new(dev, &dw), *dst = mmd_depth_stencil_new(dev, &dt);
      if (!z || !pn || !pt || !dsw || !dst) {
         printf("mali-metal: mmtest sweep nofs: %s refused: %s: FAIL\n", pn || !z ? "setup" : "the pipeline is",
                mmd_last_error());
         faults = 1;
      } else {
         NmbCommandBuffer *cb = mmd_command_buffer_new(q);
         struct NmbRenderPassDescriptor *pass = calloc(1, sizeof(*pass));
         pass->width = w;
         pass->height = h;
         pass->colors[0] = (struct NmbPassAttachment){.texture = c, .load = 2, .store = 1, .clear = {0, 0, 0, 1}};
         pass->depth = (struct NmbPassAttachment){.texture = z, .load = 2, .store = 1, .clear = {1.0}};
         const double near_vp[6] = {0, 0, w, h, 0.25, 1}, far_vp[6] = {0, 0, w, h, 0.5, 1};
         static const float tint[4] = {1, 0, 0, 1};
         NmbEncoder *enc = mmd_render_encoder_new(cb, pass);
         int f = !(enc && mmd_encoder_set_buffer(enc, 1, vbo, 0, 0) && mmd_encoder_set_bytes(enc, 1, zero, sizeof(zero), 1) &&
                   mmd_encoder_set_texture(enc, 2, white, 0) && mmd_encoder_set_sampler(enc, 2, nearest, 0) &&
                   mmd_encoder_set_bytes(enc, 2, tint, sizeof(tint), 0) &&
                   /* the depth-only pipeline: depth 0.25 over the left half */
                   mmd_render_set_pipeline(enc, pn) && mmd_render_set_depth_stencil(enc, dsw) &&
                   mmd_render_set_viewport(enc, near_vp) && mmd_render_draw(enc, 4, 4, 4, 1, 0) &&
                   /* red at depth 0.5 everywhere: behind it on the left */
                   mmd_render_set_pipeline(enc, pt) && mmd_render_set_depth_stencil(enc, dst) &&
                   mmd_render_set_viewport(enc, far_vp) && mmd_render_draw(enc, 4, 0, 4, 1, 0) && mmd_encoder_end(enc));
         if (f)
            fprintf(stderr, "mali-metal: sweep: nofs: %s\n", mmd_last_error());
         else
            f = sweep_run(cb);
         mmd_command_buffer_release(cb);
         free(pass);
         memset(got, 0x5a, px_count * 4);
         if (!mmd_texture_get_bytes(c, got, w * 4, px_count * 4, px_count * 4, all, 0, 0))
            f = 1;
         unsigned bad = 0;
         for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++)
               bad += got[y * w + x] != (x < w / 2 ? 0xff000000u : 0xffff0000u);
         const bool ok = !f && (fake || bad == 0);
         printf("mali-metal: mmtest sweep nofs: %u of %zu pixels differ (left half black: the depth-only pipeline wrote "
                "depth and no colour; right half red); row 0 at W/4 %08x 3W/4 %08x: %s%s\n",
                bad, px_count, got[w / 4], got[3 * w / 4], ok ? "PASS" : "FAIL", nothing);
         faults |= !ok;
      }
      mmd_depth_stencil_release(dsw);
      mmd_depth_stencil_release(dst);
      mmd_render_pipeline_release(pn);
      mmd_render_pipeline_release(pt);
   }
   rc = faults ? 1 : 0;
out:
   free(got);
   printf("mali-metal: mmtest sweep: %s\n", rc ? "FAIL" : "PASS");
   return rc;
}
