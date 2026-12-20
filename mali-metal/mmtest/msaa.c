/* SPDX-License-Identifier: MIT */
/*
 * mmtest msaa W H: the phone test of a multisample resolve (MM_MSAA=1), for a format the write-back averages (BGRA8)
 * and for formats it cannot, which the post-frame shader averages (src/frame.c): R16Float (Maps' on iOS 27.3, refused
 * until 20 Dec), R32Float, RGBA16Float.
 *
 * One pass of four samples a pixel, cleared to 0, with one triangle of red 1 whose long edge is a diagonal:
 * (0, 0), (W - 0.37, 0), (0, H - 0.37). Each resolved pixel is the mean of its four samples, so its red is one of
 * 0, 1/4, 1/2, 3/4, 1: 1 well inside, 0 well outside, and along the diagonal some are in between. A resolve that
 * took one sample (or none: the clear, or nothing written) has no pixel in between, or the wrong inside.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mali_metal.h"
#include "mm_tri_air.h"
#include "mmd_abi.h"

int mmtest_msaa(NmbDevice *dev, NmbQueue *q, uint32_t w, uint32_t h, bool fake);

static float
msaa_half(uint16_t v)
{
   const int e = (v >> 10) & 31, m = v & 1023;
   const float f = e == 0 ? ldexpf((float)m, -24) : e == 31 ? (m ? NAN : INFINITY) : ldexpf((float)(m + 1024), e - 25);
   return v & 0x8000 ? -f : f;
}

struct msaa_format {
   const char *name;
   uint64_t format;
   unsigned bytes;
   bool by_shader;
};

static float
msaa_red(const struct msaa_format *f, const uint8_t *px)
{
   uint16_t h16;
   float f32;
   switch (f->format) {
   case 80: /* BGRA8Unorm */
      return px[2] / 255.0f;
   case 81: /* BGRA8Unorm_sRGB (Maps' canvas): 1 and 0 are themselves; the steps between are not checked for it */
      return px[2] == 255 ? 1.0f : px[2] == 0 ? 0.0f : 0.5f;
   case 55: /* R32Float */
      memcpy(&f32, px, 4);
      return f32;
   default: /* R16Float, RGBA16Float */
      memcpy(&h16, px, 2);
      return msaa_half(h16);
   }
}

static int
msaa_one(NmbDevice *dev, NmbQueue *q, NmbFunction *vs, NmbFunction *fs, NmbTexture *white, NmbSampler *smp,
         NmbBuffer *vbo, uint32_t w, uint32_t h, const struct msaa_format *f, bool fake)
{
   int rc = 1;
   /* Maps' canvas (20 Dec: black below the first tile rows on both phones): MMTEST_BACKED=1 gives the multisampled
    * image memory (Private) and stores it as well as resolving; MMTEST_ZS=1 adds a memoryless Depth32Float_Stencil8
    * attachment of four samples; MMTEST_DRAWS=N draws the triangle N times. */
   const bool backed = getenv("MMTEST_BACKED") != NULL, zs = getenv("MMTEST_ZS") != NULL;
   const unsigned draws = getenv("MMTEST_DRAWS") ? (unsigned)strtoul(getenv("MMTEST_DRAWS"), NULL, 0) : 1;
   struct NmbTextureDescriptor td = {.type = 4, .format = f->format, .width = w, .height = h, .levels = 1, .samples = 4,
                                     .usage = 4, .options = (backed ? 2 : 3) << 4 /* Private, or memoryless */};
   NmbTexture *ms = mmd_texture_new(dev, &td);
   td = (struct NmbTextureDescriptor){.type = 4, .format = 260, .width = w, .height = h, .levels = 1, .samples = 4,
                                      .usage = 4, .options = 3 << 4};
   NmbTexture *ds = zs ? mmd_texture_new(dev, &td) : NULL;
   td = (struct NmbTextureDescriptor){.type = 2, .format = f->format, .width = w, .height = h, .levels = 1, .samples = 1,
                                      .usage = 5};
   NmbTexture *res = mmd_texture_new(dev, &td);
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = f->format, .write_mask = 0xf};
   rpd->samples = 4;
   if (zs)
      rpd->depth_format = rpd->stencil_format = 260;
   rpd->vertex_inputs = 1;
   rpd->attributes[0] = (struct NmbVertexAttribute){29, 0, 0};
   rpd->attributes[1] = (struct NmbVertexAttribute){29, 8, 0};
   rpd->layouts[0] = (struct NmbVertexLayout){16, 1, 1};
   NmbRenderPipeline *p = ms && res && (!zs || ds) ? mmd_render_pipeline_new(dev, rpd) : NULL;
   free(rpd);
   const size_t n = (size_t)w * h;
   uint8_t *got = malloc(n * f->bytes);
   NmbCommandBuffer *cb = NULL;
   if (!ms || !res || !p || !got) {
      printf("mali-metal: msaa: %s: setup refused: %s: FAIL\n", f->name, mmd_last_error());
      goto out;
   }
   cb = mmd_command_buffer_new(q);
   struct NmbRenderPassDescriptor *pass = calloc(1, sizeof(*pass));
   pass->width = w;
   pass->height = h;
   pass->samples = 4;
   pass->colors[0] = (struct NmbPassAttachment){.texture = ms, .load = 2, .store = backed ? 3 : 2, .clear = {0, 0, 0, 0},
                                                .resolve_texture = res};
   if (zs) {
      pass->depth = (struct NmbPassAttachment){.texture = ds, .load = 2, .store = 0, .clear = {1.0}};
      pass->stencil = (struct NmbPassAttachment){.texture = ds, .load = 2, .store = 0, .clear = {0}};
   }
   NmbEncoder *enc = mmd_render_encoder_new(cb, pass);
   free(pass);
   static const float zero[2], tint[4] = {1, 1, 1, 1};
   const double vp[6] = {0, 0, w, h, 0, 1};
   const bool ok = enc && mmd_render_set_pipeline(enc, p) && mmd_encoder_set_buffer(enc, 1, vbo, 0, 0) &&
                   mmd_encoder_set_bytes(enc, 1, zero, sizeof(zero), 1) && mmd_encoder_set_texture(enc, 2, white, 0) &&
                   mmd_encoder_set_sampler(enc, 2, smp, 0) && mmd_render_set_viewport(enc, vp) &&
                   mmd_encoder_set_bytes(enc, 2, tint, 16, 0);
   bool drawn = ok;
   for (unsigned i = 0; i < draws && drawn; i++)
      drawn = mmd_render_draw(enc, 3 /* triangle */, 0, 3, 1, 0);
   const bool ended = drawn && mmd_encoder_end(enc);
   if (!ended) {
      printf("mali-metal: msaa: %s: the pass is refused: %s: FAIL\n", f->name, mmd_last_error());
      goto out;
   }
   if (!mmd_command_buffer_commit(cb) || mmd_command_buffer_wait(cb, 5000) != 0 || mmd_command_buffer_status(cb) != 4) {
      char err[256] = "";
      mmd_command_buffer_error(cb, err, sizeof(err));
      printf("mali-metal: msaa: %s: the command buffer failed (status %llu): %s %s: FAIL\n", f->name,
             (unsigned long long)mmd_command_buffer_status(cb), err, mmd_last_error());
      goto out;
   }
   const uint64_t all[6] = {0, 0, 0, w, h, 1};
   memset(got, 0x5a, n * f->bytes);
   if (!mmd_texture_get_bytes(res, got, (uint64_t)w * f->bytes, n * f->bytes, n * f->bytes, all, 0, 0)) {
      printf("mali-metal: msaa: %s: the resolve image cannot be read: %s: FAIL\n", f->name, mmd_last_error());
      goto out;
   }
   /* the triangle's long edge: x / (W - 0.37) + y / (H - 0.37) = 1, at pixel centres */
   unsigned inside_bad = 0, outside_bad = 0, between = 0, off_grid = 0;
   unsigned steps[5] = {0};
   for (uint32_t y = 0; y < h; y++)
      for (uint32_t x = 0; x < w; x++) {
         const float v = msaa_red(f, got + ((size_t)y * w + x) * f->bytes);
         const float e = (x + 0.5f) / (w - 0.37f) + (y + 0.5f) / (h - 0.37f);
         const float q4 = v * 4.0f, r = roundf(q4);
         /* the distance to the edge in pixels is at least |e - 1| * min(W, H) / 2: a pixel and a half clear of it */
         const float clear_px = fabsf(e - 1.0f) * (w < h ? w : h) / 2.0f;
         if (!(fabsf(q4 - r) <= 0.03f) || r < 0 || r > 4) {
            off_grid++;
            continue;
         }
         steps[(int)r]++;
         if (clear_px > 1.5f && e < 1.0f)
            inside_bad += r != 4;
         else if (clear_px > 1.5f)
            outside_bad += r != 0;
         between += r > 0 && r < 4;
      }
   unsigned alpha_bad = 0;
   if (f->bytes == 4 && f->format != 55)
      for (uint32_t y = 0; y < h; y++)
         for (uint32_t x = 0; x < w; x++) {
            const float e = (x + 0.5f) / (w - 0.37f) + (y + 0.5f) / (h - 0.37f);
            const float clear_px = fabsf(e - 1.0f) * (w < h ? w : h) / 2.0f;
            const uint8_t a = got[((size_t)y * w + x) * 4 + 3];
            alpha_bad += clear_px > 1.5f && a != (e < 1.0f ? 255 : 0);
         }
   if (alpha_bad)
      printf("mali-metal: msaa: %s: %u pixels' alpha is not the triangle's 255 inside or the clear's 0 outside\n", f->name,
             alpha_bad);
   const bool averaged = !f->by_shader || mm_switch_resolve_shader();
   const bool good = fake || (!inside_bad && !outside_bad && !off_grid && !alpha_bad &&
                              (f->format == 81 || (averaged ? between > 0 : between == 0)));
   printf("mali-metal: msaa: %s (%s): pixels of 0, 1/4, 1/2, 3/4, 1: %u %u %u %u %u; %u not a mean of four samples, "
          "%u wrong inside, %u wrong outside, %u between on the edge: %s%s\n", f->name,
          !f->by_shader ? "the write-back's average" : averaged ? "the post-frame shader's average" : "sample 0", steps[0], steps[1], steps[2],
          steps[3], steps[4], off_grid, inside_bad, outside_bad, between, good ? "ok" : "FAIL",
          fake ? " (fake GPU: nothing executes)" : "");
   rc = good ? 0 : 1;
   if (!good && !fake) {
      /* where it is wrong: the rows that hold a wrong pixel, as runs */
      unsigned first = UINT32_MAX, last = 0, bad_rows = 0;
      for (uint32_t y = 0; y < h; y++) {
         bool bad = false;
         for (uint32_t x = 0; x < w && !bad; x++) {
            const float v = msaa_red(f, got + ((size_t)y * w + x) * f->bytes);
            const float e = (x + 0.5f) / (w - 0.37f) + (y + 0.5f) / (h - 0.37f);
            const float clear_px = fabsf(e - 1.0f) * (w < h ? w : h) / 2.0f;
            bad = clear_px > 1.5f && (e < 1.0f ? v != 1.0f : v != 0.0f);
         }
         if (bad) {
            bad_rows++;
            first = y < first ? y : first;
            last = y;
         }
      }
      printf("mali-metal: msaa: %s: %u of %u rows hold a wrong pixel, the first row %u, the last %u\n", f->name, bad_rows,
             h, first, last);
   }
out:
   if (ds)
      mmd_texture_release(ds);
   if (cb)
      mmd_command_buffer_release(cb);
   if (p)
      mmd_render_pipeline_release(p);
   if (ms)
      mmd_texture_release(ms);
   if (res)
      mmd_texture_release(res);
   free(got);
   return rc;
}

int
mmtest_msaa(NmbDevice *dev, NmbQueue *q, uint32_t w, uint32_t h, bool fake)
{
   printf("mali-metal: mmtest msaa %ux%u (MM_MSAA %s, MM_RESOLVE_SHADER %s: %s)\n", w, h, mm_switch_msaa() ? "on" : "off",
          mm_switch_resolve_shader() ? "on" : "off",
          mm_switch_resolve_shader() ? "the three float formats are averaged by the post-frame shader"
                                     : "the three float formats take sample 0, so no pixel of theirs is in between");
   static const struct msaa_format formats[] = {
      {"BGRA8Unorm", 80, 4, false},
      {"BGRA8Unorm_sRGB", 81, 4, false},
      {"R16Float", 25, 2, true},
      {"R32Float", 55, 4, true},
      {"RGBA16Float", 115, 8, true},
   };
   struct NmbTextureDescriptor td = {.type = 2, .format = 70, .width = 64, .height = 64, .levels = 1, .samples = 1};
   NmbTexture *white = mmd_texture_new(dev, &td);
   struct NmbSamplerDescriptor sd = {.min_filter = 0, .mag_filter = 0, .normalized = 1, .lod_max = 1000};
   NmbSampler *smp = mmd_sampler_new(dev, &sd);
   NmbLibrary *lv = mmd_library_new(dev, mm_tint_vs_bc, mm_tint_vs_bc_size, true);
   NmbLibrary *lf = mmd_library_new(dev, mm_tint_fs_bc, mm_tint_fs_bc_size, true);
   NmbFunction *vs = lv ? mmd_function_new(lv, "mm_tint_vs") : NULL, *fs = lf ? mmd_function_new(lf, "mm_tint_fs") : NULL;
   /* (position in clip space, uv) of the triangle (0, 0), (W - 0.37, 0), (0, H - 0.37) in pixels, y down */
   const float x1 = 2.0f * (w - 0.37f) / w - 1.0f, y1 = 1.0f - 2.0f * (h - 0.37f) / h;
   const float verts[12] = {-1, 1, 0, 0, x1, 1, 1, 0, -1, y1, 0, 1};
   NmbBuffer *vbo = mmd_buffer_new(dev, sizeof(verts), 0, verts);
   uint32_t *ones = malloc(64 * 64 * 4);
   const uint64_t r64[6] = {0, 0, 0, 64, 64, 1};
   int rc = 1;
   if (!white || !smp || !vs || !fs || !vbo || !ones) {
      fprintf(stderr, "mali-metal: msaa: setup: %s\n", mmd_last_error());
      goto out;
   }
   memset(ones, 0xff, 64 * 64 * 4);
   if (!mmd_texture_replace(white, r64, 0, 0, ones, 256, 0, 64 * 64 * 4)) {
      fprintf(stderr, "mali-metal: msaa: setup: %s\n", mmd_last_error());
      goto out;
   }
   rc = 0;
   for (unsigned i = 0; i < sizeof(formats) / sizeof(formats[0]); i++)
      rc |= msaa_one(dev, q, vs, fs, white, smp, vbo, w, h, &formats[i], fake);
   printf("mali-metal: mmtest msaa: %s\n", rc ? "FAIL" : mm_switch_resolve_shader()
                                                             ? "all four formats resolve to the mean of their samples"
                                                             : "BGRA8 resolves to the mean, the float formats to sample 0");
out:
   free(ones);
   return rc;
}
