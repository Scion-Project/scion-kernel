/* SPDX-License-Identifier: MIT */
/*
 * N11: textures over extended-range IOSurfaces. backboardd's wide-colour layers are IOSurfaces of pixel format 'w30r'
 * (32 bits a pixel, 10-bit extended-range blue, green, red), drawn and sampled as MTLPixelFormatBGR10_XR (554); every
 * one was refused ("texture over iosurface ... fmt 554 ... refused"). Such a texture is held in an RGBA16Float shadow
 * now: the surface's codes are converted into it before a pass that reads it, and back after a pass that writes it
 * (src/objects.c, mo_texture_new_xr). The surfaces here are page-aligned memory imported as no-copy buffers, as the
 * frontend imports an IOSurface's pages.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mm_test.h"
#include "mmd_abi.h"
#include "mm_tri_air.h"

/* the test's own half decoder (not the driver's) */
static float
n11_half(uint16_t h)
{
   const int exp = (h >> 10) & 31, mant = h & 1023;
   const float v = exp ? ldexpf((float)(mant | 1024), exp - 25) : ldexpf((float)mant, -24);
   return (h & 0x8000) ? -v : v;
}

/* a half within half a unit of its last place of v (|v| in the half's normal range or 0) */
static bool
n11_half_is(uint16_t h, float v)
{
   if (v == 0.0f)
      return (h & 0x7fff) == 0;
   int e;
   frexpf(fabsf(v), &e);
   return fabsf(n11_half(h) - v) <= ldexpf(1.0f, e - 12) * 1.0001f;
}

static uint32_t
n11_w30r(unsigned r, unsigned g, unsigned b)
{
   return (uint32_t)b | (uint32_t)g << 10 | (uint32_t)r << 20;
}

/* the codes of pixel i of the test surface: every corner of the range, below 0 and above 1 among them */
static void
n11_codes(unsigned i, unsigned salt, unsigned c[3])
{
   static const unsigned some[] = {0, 1, 100, 383, 384, 385, 639, 893, 894, 895, 1000, 1022, 1023};
   const unsigned n = sizeof(some) / sizeof(some[0]);
   c[0] = some[(i + salt) % n];
   c[1] = some[(i * 3 + 1 + salt) % n];
   c[2] = some[(i * 7 + 2 + salt) % n];
}

struct n11_frame {
   NmbDevice *dev;
   struct mm_fake_gpu *f;
   NmbQueue *q;
   NmbLibrary *vl, *fl;
   NmbFunction *vs, *fs;
   NmbBuffer *vbo;
   NmbSampler *smp;
};

static bool
n11_open(struct n11_frame *fr)
{
   memset(fr, 0, sizeof(*fr));
   fr->dev = mmd_device_open("fake", NULL);
   if (!fr->dev)
      return false;
   fr->f = mm_objects_fake_gpu(fr->dev);
   fr->q = mmd_queue_new(fr->dev);
   fr->vl = mmd_library_new(fr->dev, mm_tri_vs_bc, mm_tri_vs_bc_size, true);
   fr->fl = mmd_library_new(fr->dev, mm_tri_fs_bc, mm_tri_fs_bc_size, true);
   fr->vs = fr->vl ? mmd_function_new(fr->vl, "mm_tri_vs") : NULL;
   fr->fs = fr->fl ? mmd_function_new(fr->fl, "mm_tri_fs") : NULL;
   const float v[] = {-1, -1, 0, 1, 1, -1, 1, 1, -1, 1, 0, 0, 1, 1, 1, 0};
   fr->vbo = mmd_buffer_new(fr->dev, sizeof(v), 0, v);
   struct NmbSamplerDescriptor sd = {.min_filter = 0, .mag_filter = 0, .normalized = 1, .lod_max = 1000};
   fr->smp = mmd_sampler_new(fr->dev, &sd);
   return fr->vs && fr->fs && fr->vbo && fr->smp;
}

static void
n11_close(struct n11_frame *fr)
{
   mmd_sampler_release(fr->smp);
   mmd_buffer_release(fr->vbo);
   mmd_function_release(fr->vs);
   mmd_function_release(fr->fs);
   mmd_library_release(fr->vl);
   mmd_library_release(fr->fl);
   mmd_queue_release(fr->q);
   mmd_device_release(fr->dev);
}

static NmbRenderPipeline *
n11_pipeline(struct n11_frame *fr, uint64_t format)
{
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = fr->vs;
   rpd->fragment = fr->fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = format, .write_mask = 0xf};
   rpd->vertex_inputs = 1;
   rpd->attributes[0] = (struct NmbVertexAttribute){29, 0, 30};
   rpd->attributes[1] = (struct NmbVertexAttribute){29, 8, 30};
   rpd->layouts[30] = (struct NmbVertexLayout){16, 1, 1};
   NmbRenderPipeline *rp = mmd_render_pipeline_new(fr->dev, rpd);
   free(rpd);
   return rp;
}

/* One pass into TARGET (load, store) drawing a quad that samples SAMPLED (or no draw, no texture); committed and waited
 * for. The chains' first submission index in *sub; the command buffer (its passes' descriptors) in *keep, when asked,
 * for the caller to decode and release. */
static bool
n11_pass_keep(struct n11_frame *fr, NmbRenderPipeline *rp, NmbTexture *target, uint64_t load, uint64_t store,
              NmbTexture *sampled, unsigned *sub, NmbCommandBuffer **keep)
{
   struct NmbTextureDescriptor td;
   mmd_texture_describe(target, &td);
   struct NmbRenderPassDescriptor *pass = calloc(1, sizeof(*pass));
   pass->colors[0] = (struct NmbPassAttachment){.texture = target, .load = load, .store = store};
   pass->width = td.width;
   pass->height = td.height;
   NmbCommandBuffer *cb = mmd_command_buffer_new(fr->q);
   NmbEncoder *e = cb ? mmd_render_encoder_new(cb, pass) : NULL;
   *sub = fr->f->nr_submits;
   bool ok = e != NULL;
   if (ok && sampled)
      ok = mmd_render_set_pipeline(e, rp) && mmd_encoder_set_buffer(e, 1, fr->vbo, 0, 30) &&
           mmd_encoder_set_texture(e, 2, sampled, 0) && mmd_encoder_set_sampler(e, 2, fr->smp, 0) &&
           mmd_render_draw(e, 4, 0, 4, 1, 0);
   if (ok)
      ok = mmd_encoder_end(e);
   else if (e)
      mmd_encoder_discard(e);
   ok = ok && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0 &&
        mmd_command_buffer_status(cb) == 4;
   if (keep)
      *keep = cb;
   else
      mmd_command_buffer_release(cb);
   free(pass);
   return ok;
}

static bool
n11_pass(struct n11_frame *fr, NmbRenderPipeline *rp, NmbTexture *target, uint64_t load, uint64_t store,
         NmbTexture *sampled, unsigned *sub)
{
   return n11_pass_keep(fr, rp, target, load, store, sampled, sub, NULL);
}

static bool
n11_text_has_address(const char *text, uint64_t gpu)
{
   char a[32];
   snprintf(a, sizeof(a), "0x%llx", (unsigned long long)gpu);
   return text && strstr(text, a);
}

enum { W = 13, H = 5, PITCH = 64 }; /* 13 * 4 = 52 bytes a row, 12 of padding */

/* A BGR10_XR surface, sampled: its texture builds, the draw's texture descriptor is the shadow's (RGBA16Float), and the
 * shadow holds (code - 384) / 510 of each channel; a change of the surface reaches the shadow before the next pass, an
 * unchanged surface is not converted again. */
static void
test_xr_sample(void)
{
   struct n11_frame fr;
   if (!n11_open(&fr)) {
      CHECK(false, "the frame: %s", mmd_last_error());
      n11_close(&fr);
      return;
   }
   uint8_t *mem = NULL;
   CHECK(posix_memalign((void **)&mem, 16384, 16384) == 0, "surface memory");
   memset(mem, 0xa5, 16384);
   const uint64_t base = 4096; /* the plane's place in the imported pages */
   for (unsigned y = 0; y < H; y++)
      for (unsigned x = 0; x < W; x++) {
         unsigned c[3];
         n11_codes(y * W + x, 0, c);
         const uint32_t w = n11_w30r(c[0], c[1], c[2]);
         memcpy(mem + base + y * PITCH + x * 4, &w, 4);
      }
   NmbBuffer *sbuf = mmd_buffer_new_no_copy(fr.dev, mem, 16384, 0);
   struct NmbTextureDescriptor td = {.type = 2, .format = 554, .width = W, .height = H, .levels = 1, .samples = 1,
                                     .usage = 1};
   const struct NmbSurfacePlane sp = {.offset = base, .bytes_per_row = PITCH, .pixel_format = 0x77333072 /* w30r */};
   NmbTexture *xr = sbuf ? mmd_texture_new_iosurface(sbuf, &td, &sp) : NULL;
   CHECK(xr, "a BGR10_XR texture over a 'w30r' IOSurface builds: %s", mmd_last_error());
   void *shadow = NULL;
   uint64_t sgpu = 0, spitch = 0;
   struct mm_xr_stats st0 = {0}, st = {0};
   CHECK(xr && mm_objects_texture_xr(xr, &shadow, &sgpu, &spitch, &st0) && shadow && spitch >= W * 8 &&
            st0.loads == 0,
         "it is held in a shadow of RGBA16Float (pitch %llu), nothing converted before a pass",
         (unsigned long long)spitch);
   struct NmbTextureDescriptor got = {0};
   if (xr)
      mmd_texture_describe(xr, &got);
   CHECK(got.format == 554, "it keeps its Metal format (%llu)", (unsigned long long)got.format);
   /* narrower rows than 13 pixels of 4 bytes: refused */
   const struct NmbSurfacePlane narrow = {.offset = base, .bytes_per_row = 48};
   CHECK(sbuf && !mmd_texture_new_iosurface(sbuf, &td, &narrow), "rows narrower than the texture refused");

   struct NmbTextureDescriptor ttd = {.type = 2, .format = 80, .width = 32, .height = 32, .levels = 1, .samples = 1};
   NmbTexture *target = mmd_texture_new(fr.dev, &ttd);
   NmbRenderPipeline *rp = n11_pipeline(&fr, 80);
   unsigned sub = 0;
   NmbCommandBuffer *kept = NULL;
   CHECK(xr && target && rp && n11_pass_keep(&fr, rp, target, 2, 1, xr, &sub, &kept), "a pass sampling it: %s",
         mmd_last_error());
   if (xr)
      mm_objects_texture_xr(xr, &shadow, &sgpu, &spitch, &st);
   CHECK(st.loads == 1 && st.rows_converted == H, "converted before the pass: %llu loads, %llu rows",
         (unsigned long long)st.loads, (unsigned long long)st.rows_converted);

   /* the shadow's bytes: R, G, B as (code - 384) / 510, A 1.0 */
   unsigned good = 0, bias_twin = 0, exact = 0;
   for (unsigned y = 0; shadow && y < H; y++)
      for (unsigned x = 0; x < W; x++) {
         unsigned c[3];
         n11_codes(y * W + x, 0, c);
         const uint16_t *px = (const uint16_t *)((const uint8_t *)shadow + y * spitch) + x * 4;
         bool ok = px[3] == 0x3c00, twin = true;
         for (unsigned k = 0; k < 3; k++) {
            ok &= n11_half_is(px[k], ((float)c[k] - 384.0f) / 510.0f);
            /* twin: the bias of a 10-bit UNORM-like reading, 383 / 512 -- the shadow is not that */
            twin &= n11_half_is(px[k], ((float)c[k] - 383.0f) / 512.0f);
         }
         good += ok;
         bias_twin += twin;
      }
   /* a few by their bits: 384 -> 0, 894 -> 1.0, 0 -> -0.75294 (0xba06), 1023 -> 1.25294 (0x3d03) */
   const uint16_t *row0 = shadow ? (const uint16_t *)shadow : NULL;
   for (unsigned x = 0; row0 && x < W; x++) {
      unsigned c[3];
      n11_codes(x, 0, c);
      for (unsigned k = 0; k < 3; k++) {
         const uint16_t want = c[k] == 384 ? 0x0000 : c[k] == 894 ? 0x3c00 : c[k] == 0 ? 0xba06 : c[k] == 1023 ? 0x3d03 : 1;
         exact += want != 1 && row0[x * 4 + k] == want;
         exact += want != 1 && row0[x * 4 + k] != want ? 1000 : 0;
      }
   }
   CHECK(good == W * H, "the shadow holds (code - 384) / 510, alpha 1: %u of %u pixels", good, W * H);
   CHECK(exact > 0 && exact < 1000, "384, 894, 0 and 1023 as 0x0000, 0x3c00, 0xba06 and 0x3d03 (%u)", exact);
   CHECK(bias_twin == 0, "twin: no pixel reads as a 383 / 512 bias (%u)", bias_twin);

   /* the draw's texture descriptor is the shadow's: its address and RGBA16F; the surface's address in none */
   char *text = NULL;
   const bool dec = sub < fr.f->nr_submits && mm_test_decode(fr.f, fr.f->submits[sub % MM_FAKE_MAX_SUBMITS].vtc_jc, &text);
   CHECK(dec, "pandecode accepts the sampling pass:\n%s", text ? text : "");
   CHECK(n11_text_has_address(text, sgpu) && text && strstr(text, "RGBA16F"),
         "its texture descriptor is the shadow's, at 0x%llx, of RGBA16F", (unsigned long long)sgpu);
   CHECK(sbuf && !n11_text_has_address(text, mmd_buffer_gpu_address(sbuf) + base),
         "twin: no descriptor names the packed surface itself");
   if (getenv("MM_TEST_DUMP"))
      mm_test_dump("N11 sampling pass", text);
   free(text);
   mmd_command_buffer_release(kept);

   /* unchanged: the next pass compares and converts nothing */
   CHECK(xr && n11_pass(&fr, rp, target, 2, 1, xr, &sub), "a second pass: %s", mmd_last_error());
   if (xr)
      mm_objects_texture_xr(xr, &shadow, &sgpu, &spitch, &st);
   CHECK(st.loads == 2 && st.rows_converted == H, "an unchanged surface is not converted again (%llu rows)",
         (unsigned long long)st.rows_converted);

   /* another process writes row 3: before the next pass it reaches the shadow, and only it is converted */
   const uint32_t neww = n11_w30r(1023, 0, 639);
   memcpy(mem + base + 3 * PITCH + 5 * 4, &neww, 4);
   const uint16_t *p35 = shadow ? (const uint16_t *)((const uint8_t *)shadow + 3 * spitch) + 5 * 4 : NULL;
   const bool stale = p35 && !(p35[0] == 0x3d03 && p35[1] == 0xba06 && n11_half_is(p35[2], 0.5f));
   CHECK(stale, "twin: before a pass, the shadow is the old surface (the change is not converted yet)");
   CHECK(xr && n11_pass(&fr, rp, target, 2, 1, xr, &sub), "a third pass: %s", mmd_last_error());
   if (xr)
      mm_objects_texture_xr(xr, &shadow, &sgpu, &spitch, &st);
   CHECK(p35 && p35[0] == 0x3d03 && p35[1] == 0xba06 && n11_half_is(p35[2], 0.5f) && st.rows_converted == H + 1,
         "the changed pixel reaches the shadow before the pass (%04x %04x %04x), one row converted (%llu)",
         p35 ? p35[0] : 0, p35 ? p35[1] : 0, p35 ? p35[2] : 0, (unsigned long long)st.rows_converted);

   /* a view of it (the frontend's newTextureViewWithPixelFormat:) reads through the same shadow */
   NmbTexture *view = xr ? mmd_texture_new_view(xr, 554, 0, NULL, NULL, true) : NULL;
   const uint32_t neww2 = n11_w30r(384, 894, 384);
   memcpy(mem + base + 0 * PITCH + 0 * 4, &neww2, 4);
   CHECK(view && n11_pass(&fr, rp, target, 2, 1, view, &sub) && row0 && row0[0] == 0 && row0[1] == 0x3c00,
         "a view of it: the root's shadow is filled before the pass: %s", mmd_last_error());
   mmd_texture_release(view);

   /* what the CPU and blits cannot do to it, by name */
   uint8_t px[8];
   const uint64_t one[6] = {0, 0, 0, 1, 1, 1};
   CHECK(xr && !mmd_texture_get_bytes(xr, px, 8, 0, 8, one, 0, 0) && strstr(mmd_last_error(), "not supported"),
         "getBytes refused by name: %s", mmd_last_error());
   NmbCommandBuffer *cb = mmd_command_buffer_new(fr.q);
   NmbEncoder *be = cb ? mmd_blit_encoder_new(cb) : NULL;
   const uint64_t o[3] = {0, 0, 0}, sz[3] = {1, 1, 1};
   CHECK(be && xr && !mmd_blit_copy_texture(be, xr, 0, 0, o, sz, target, 0, 0, o) &&
            strstr(mmd_last_error(), "extended-range"),
         "a blit from it refused by name: %s", mmd_last_error());
   if (be)
      mmd_encoder_end(be);
   mmd_command_buffer_release(cb);
   /* the two-plane XR10 family over a surface: refused by name */
   struct NmbTextureDescriptor tp = td;
   tp.format = 550;
   CHECK(sbuf && !mmd_texture_new_iosurface(sbuf, &tp, &sp) && strstr(mmd_last_error(), "two-plane extended-range"),
         "RGB10A8_2P_XR10 over a surface refused by name: %s", mmd_last_error());

   mmd_render_pipeline_release(rp);
   mmd_texture_release(target);
   mmd_texture_release(xr);
   mmd_buffer_release(sbuf);
   free(mem);
   n11_close(&fr);
}

/* A BGR10_XR surface rendered into: after the pass, the shadow's values are the surface's codes -- rounded, clamped
 * to 0..1023, bits 30-31 zero, the row padding untouched; a pass that does not store leaves the surface alone. */
static void
test_xr_store(void)
{
   struct n11_frame fr;
   if (!n11_open(&fr)) {
      CHECK(false, "the frame: %s", mmd_last_error());
      n11_close(&fr);
      return;
   }
   uint8_t *mem = NULL;
   CHECK(posix_memalign((void **)&mem, 16384, 16384) == 0, "surface memory");
   memset(mem, 0xa5, 16384);
   NmbBuffer *sbuf = mmd_buffer_new_no_copy(fr.dev, mem, 16384, 0);
   struct NmbTextureDescriptor td = {.type = 2, .format = 554, .width = W, .height = H, .levels = 1, .samples = 1,
                                     .usage = 5};
   const struct NmbSurfacePlane sp = {.offset = 0, .bytes_per_row = PITCH, .pixel_format = 0x77333072};
   NmbTexture *xr = sbuf ? mmd_texture_new_iosurface(sbuf, &td, &sp) : NULL;
   NmbRenderPipeline *rp = n11_pipeline(&fr, 554); /* a pipeline for the XR format renders RGBA16Float */
   CHECK(xr && rp, "an XR surface texture and a pipeline for BGR10_XR: %s", mmd_last_error());
   void *shadow = NULL;
   uint64_t sgpu = 0, spitch = 0;
   struct mm_xr_stats st = {0};
   if (xr)
      mm_objects_texture_xr(xr, &shadow, &sgpu, &spitch, &st);
   /* what the GPU would write (the fake GPU runs nothing): values in and past [0, 1] */
   static const float vals[] = {0.0f, 1.0f, 0.5f, -0.5f, 1.2f, 2.0f, -1.0f, 0.25f, 1.25294f, -0.752941f, 0.001f};
   const unsigned nv = sizeof(vals) / sizeof(vals[0]);
   for (unsigned y = 0; shadow && y < H; y++)
      for (unsigned x = 0; x < W; x++) {
         uint16_t *px = (uint16_t *)((uint8_t *)shadow + y * spitch) + x * 4;
         for (unsigned k = 0; k < 4; k++) {
            /* the test's own float -> half for these values: exact or nearly (the check below allows rounding) */
            const float v = vals[(y * W + x + k * 3) % nv];
            const float a = fabsf(v);
            int e;
            const float m = frexpf(a, &e);
            uint16_t h = a == 0.0f ? 0 : (uint16_t)(((e + 14) << 10) | (unsigned)lrintf((m * 2 - 1) * 1024));
            px[k] = v < 0 ? (uint16_t)(h | 0x8000) : h;
         }
      }
   /* the pass: decoded, its render target is the shadow */
   unsigned sub = 0;
   NmbCommandBuffer *kept = NULL;
   CHECK(xr && n11_pass_keep(&fr, rp, xr, 0 /* don't care */, 1, NULL, &sub, &kept), "a pass storing it: %s",
         mmd_last_error());
   char *text = NULL;
   const bool dec = sub < fr.f->nr_submits && mm_test_decode(fr.f, fr.f->submits[sub % MM_FAKE_MAX_SUBMITS].frag_jc, &text);
   CHECK(dec && n11_text_has_address(text, sgpu), "the fragment chain renders into the shadow at 0x%llx:\n%s",
         (unsigned long long)sgpu, text ? text : "");
   CHECK(sbuf && !n11_text_has_address(text, mmd_buffer_gpu_address(sbuf)), "twin: not into the packed surface");
   free(text);
   mmd_command_buffer_release(kept);
   if (xr)
      mm_objects_texture_xr(xr, &shadow, &sgpu, &spitch, &st);
   CHECK(st.stores == 1 && st.loads == 0, "stored once after the pass, nothing loaded (don't care): %llu, %llu",
         (unsigned long long)st.stores, (unsigned long long)st.loads);
   unsigned good = 0, bias_twin = 0, pad = 0;
   for (unsigned y = 0; shadow && y < H; y++) {
      for (unsigned x = 0; x < W; x++) {
         const uint16_t *px = (const uint16_t *)((const uint8_t *)shadow + y * spitch) + x * 4;
         uint32_t w;
         memcpy(&w, mem + y * PITCH + x * 4, 4);
         const unsigned got[3] = {(w >> 20) & 1023, (w >> 10) & 1023, w & 1023};
         bool ok = (w >> 30) == 0, twin = true;
         for (unsigned k = 0; k < 3; k++) {
            const float v = n11_half(px[k]) * 510.0f + 384.0f;
            const unsigned want = v <= 0 ? 0 : v >= 1023 ? 1023 : (unsigned)lrintf(v);
            ok &= got[k] == want;
            const float t = n11_half(px[k]) * 512.0f + 383.0f; /* twin: a wrong bias */
            twin &= got[k] == (t <= 0 ? 0u : t >= 1023 ? 1023u : (unsigned)lrintf(t));
         }
         good += ok;
         bias_twin += twin;
      }
      for (unsigned b = W * 4; b < PITCH; b++)
         pad += mem[y * PITCH + b] == 0xa5;
   }
   CHECK(good == W * H, "the surface holds round(v * 510 + 384) clamped to 0..1023, bits 30-31 zero: %u of %u", good,
         W * H);
   CHECK(bias_twin < W * H / 4, "twin: not round(v * 512 + 383) (%u of %u match it)", bias_twin, W * H);
   CHECK(pad == (PITCH - W * 4) * H, "the rows' padding is untouched (%u)", pad);
   /* by value: pixel 0 is R 0.0, G 0.25 (x + k * 3: vals[3] -0.5? see below) -- spot-check the ends of the range */
   uint32_t w0;
   memcpy(&w0, mem, 4);
   /* pixel 0: R vals[0] = 0 -> 384, G vals[3] = -0.5 -> 129, B vals[6] = -1 -> 0 (clamped) */
   CHECK(((w0 >> 20) & 1023) == 384 && ((w0 >> 10) & 1023) == 129 && (w0 & 1023) == 0,
         "pixel 0: 0.0, -0.5, -1.0 as 384, 129, 0: %u %u %u", (w0 >> 20) & 1023, (w0 >> 10) & 1023, w0 & 1023);
   uint32_t w2;
   memcpy(&w2, mem + 2 * 4, 4);
   /* pixel 2: R vals[2] 0.5 -> 639, G vals[5] 2.0 -> 1023 (clamped), B vals[8] 1.25294 -> 1023 */
   CHECK(((w2 >> 20) & 1023) == 639 && ((w2 >> 10) & 1023) == 1023 && (w2 & 1023) == 1023,
         "pixel 2: 0.5, 2.0, 1.25294 as 639, 1023, 1023: %u %u %u", (w2 >> 20) & 1023, (w2 >> 10) & 1023, w2 & 1023);

   /* twin: a pass that does not store (MTLStoreActionDontCare) writes nothing back */
   uint8_t before[PITCH * H];
   memcpy(before, mem, sizeof(before));
   if (shadow)
      memset(shadow, 0, spitch * H);
   CHECK(xr && n11_pass(&fr, rp, xr, 0, 0, NULL, &sub) && !memcmp(before, mem, sizeof(before)),
         "twin: a pass of store action don't-care leaves the surface alone");
   /* ... and what it left in the shadow is not the surface: the next pass that loads converts the surface again */
   /* load and store: the surface's codes round-trip through the shadow unchanged */
   CHECK(xr && n11_pass(&fr, rp, xr, 1, 1, NULL, &sub) && !memcmp(before, mem, sizeof(before)),
         "loaded and stored: every code round-trips through RGBA16Float");
   if (xr)
      mm_objects_texture_xr(xr, &shadow, &sgpu, &spitch, &st);
   CHECK(st.loads == 1 && st.rows_converted == H, "after the don't-care pass every row was converted again (%llu loads, "
         "%llu rows)", (unsigned long long)st.loads, (unsigned long long)st.rows_converted);

   mmd_render_pipeline_release(rp);
   mmd_texture_release(xr);
   mmd_buffer_release(sbuf);
   free(mem);
   n11_close(&fr);
}

/* Every code of every channel through a load and a store: BGRA10_XR (codes in bits 6-15 of 16-bit chunks, alpha
 * clamped to [0, 1]) and the sRGB variant of BGR10_XR. */
static void
test_xr_round_trip(void)
{
   struct n11_frame fr;
   if (!n11_open(&fr)) {
      CHECK(false, "the frame: %s", mmd_last_error());
      n11_close(&fr);
      return;
   }
   NmbRenderPipeline *rp = n11_pipeline(&fr, 552);
   static const uint64_t fmts[2] = {552, 555};
   for (unsigned f = 0; f < 2; f++) {
      const unsigned bpp = fmts[f] == 552 ? 8 : 4, w = 1024;
      uint8_t *mem = NULL;
      CHECK(posix_memalign((void **)&mem, 16384, 16384) == 0, "surface memory");
      for (unsigned x = 0; x < w; x++) {
         if (bpp == 8) {
            const uint16_t ch[4] = {(uint16_t)(x << 6), (uint16_t)(((x * 5) & 1023) << 6),
                                    (uint16_t)(((x * 7 + 3) & 1023) << 6), (uint16_t)(((x * 3) & 1023) << 6)};
            memcpy(mem + x * 8, ch, 8);
         } else {
            const uint32_t v = n11_w30r((x * 7 + 3) & 1023, (x * 5) & 1023, x);
            memcpy(mem + x * 4, &v, 4);
         }
      }
      uint8_t *before = malloc(w * bpp);
      memcpy(before, mem, w * bpp);
      NmbBuffer *sbuf = mmd_buffer_new_no_copy(fr.dev, mem, 16384, 0);
      struct NmbTextureDescriptor td = {.type = 2, .format = fmts[f], .width = w, .height = 1, .levels = 1, .samples = 1};
      const struct NmbSurfacePlane sp = {.offset = 0, .bytes_per_row = w * bpp};
      NmbTexture *xr = sbuf ? mmd_texture_new_iosurface(sbuf, &td, &sp) : NULL;
      unsigned sub = 0;
      CHECK(xr && rp && n11_pass(&fr, rp, xr, 1, 1, NULL, &sub), "format %llu loaded and stored: %s",
            (unsigned long long)fmts[f], mmd_last_error());
      void *shadow = NULL;
      uint64_t sgpu = 0, spitch = 0;
      struct mm_xr_stats st = {0};
      if (xr)
         mm_objects_texture_xr(xr, &shadow, &sgpu, &spitch, &st);
      unsigned colour = 0, alpha = 0, srgb = 0;
      for (unsigned x = 0; x < w; x++) {
         if (bpp == 8) {
            uint16_t a[4], b[4];
            memcpy(a, before + x * 8, 8);
            memcpy(b, mem + x * 8, 8);
            colour += a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
            const unsigned ac = a[3] >> 6, want = ac < 384 ? 384 : ac > 894 ? 894 : ac;
            alpha += (b[3] >> 6) == want && (b[3] & 63) == 0;
         } else {
            colour += !memcmp(before + x * 4, mem + x * 4, 4);
         }
      }
      if (fmts[f] == 555 && shadow) {
         /* blue is code x: 894 is 1.0, 639 (sRGB 0.5) is linear 0.21404, 384 is 0 */
         const uint16_t *px = shadow;
         srgb = px[894 * 4 + 2] == 0x3c00 && n11_half_is(px[639 * 4 + 2], 0.21404114f) && px[384 * 4 + 2] == 0 &&
                n11_half_is(px[129 * 4 + 2], -0.21404114f);
         /* twin: not the linear reading */
         srgb &= !n11_half_is(px[639 * 4 + 2], 0.5f);
      }
      CHECK(colour == w, "format %llu: all %u codes of each colour channel round-trip (%u)",
            (unsigned long long)fmts[f], w, colour);
      if (bpp == 8)
         CHECK(alpha == w, "BGRA10_XR: alpha clamped to [384, 894] both ways, padding bits zero (%u of %u)", alpha, w);
      if (fmts[f] == 555)
         CHECK(srgb, "BGR10_XR_sRGB: the shadow is linear (sRGB 0.5 -> 0.21404, -0.5 -> -0.21404), not the codes'"
                     " own reading");
      mmd_texture_release(xr);
      mmd_buffer_release(sbuf);
      free(before);
      free(mem);
   }
   mmd_render_pipeline_release(rp);
   n11_close(&fr);
}

/* The conversion's cost (printed, not checked): the phone's surface (207x426) and a full screen (1440x2960). */
static void
test_xr_cost(void)
{
   struct n11_frame fr;
   if (!n11_open(&fr)) {
      n11_close(&fr);
      return;
   }
   NmbRenderPipeline *rp = n11_pipeline(&fr, 80);
   struct NmbTextureDescriptor ttd = {.type = 2, .format = 80, .width = 32, .height = 32, .levels = 1, .samples = 1};
   NmbTexture *target = mmd_texture_new(fr.dev, &ttd);
   static const unsigned sizes[2][2] = {{207, 426}, {1440, 2960}};
   for (unsigned s = 0; s < 2; s++) {
      const unsigned w = sizes[s][0], h = sizes[s][1];
      const uint64_t pitch = (w * 4 + 63) & ~63u, size = (pitch * h + 16383) & ~16383ull;
      uint8_t *mem = NULL;
      if (posix_memalign((void **)&mem, 16384, size))
         continue;
      for (uint64_t i = 0; i < size / 4; i++)
         ((uint32_t *)mem)[i] = (uint32_t)(i * 2654435761u) & 0x3fffffff;
      NmbBuffer *sbuf = mmd_buffer_new_no_copy(fr.dev, mem, size, 0);
      struct NmbTextureDescriptor td = {.type = 2, .format = 554, .width = w, .height = h, .levels = 1, .samples = 1};
      const struct NmbSurfacePlane sp = {.offset = 0, .bytes_per_row = pitch};
      NmbTexture *xr = sbuf ? mmd_texture_new_iosurface(sbuf, &td, &sp) : NULL;
      struct mm_xr_stats a = {0}, b = {0}, c = {0};
      void *shadow;
      uint64_t sgpu, spitch;
      unsigned sub;
      /* sampled twice (converted, then compared), then rendered into and stored */
      bool ok = xr && target && n11_pass(&fr, rp, target, 2, 1, xr, &sub) &&
                mm_objects_texture_xr(xr, &shadow, &sgpu, &spitch, &a);
      ok = ok && n11_pass(&fr, rp, target, 2, 1, xr, &sub) && mm_objects_texture_xr(xr, &shadow, &sgpu, &spitch, &b);
      ok = ok && n11_pass(&fr, rp, xr, 0, 1, NULL, &sub) && mm_objects_texture_xr(xr, &shadow, &sgpu, &spitch, &c);
      CHECK(ok && b.rows_converted == h, "%ux%u: converted once, compared the second time (%llu rows)", w, h,
            (unsigned long long)b.rows_converted);
      printf("mali-metal: N11 XR %ux%u on this host: load %llu us, unchanged load %llu us, store %llu us\n", w, h,
             (unsigned long long)a.load_us, (unsigned long long)(b.load_us - a.load_us),
             (unsigned long long)c.store_us);
      mmd_texture_release(xr);
      mmd_buffer_release(sbuf);
      free(mem);
   }
   mmd_texture_release(target);
   mmd_render_pipeline_release(rp);
   n11_close(&fr);
}

void
mm_test_n11_xr(void)
{
   test_xr_sample();
   test_xr_store();
   test_xr_round_trip();
   test_xr_cost();
}

/* N12: Settings' search bar is a two-plane 'b3a8' IOSurface (CoreVideo's kCVPixelFormatType_30RGBLE_8A_BiPlanar:
 * plane 0 the colour words of 'w30r', plane 1 an 8-bit alpha byte a pixel) that Core Animation draws and samples as
 * RGB10A8_2P_XR10 (550) over plane 0; N11 refused it ("plane 0 of a planar IOSurface"), and the refusal marker sent
 * the next launch to metal2vulkan. Here: a 13x5 surface, plane 0 at 64 bytes a row, plane 1 at 32 bytes a row after
 * a gap; sampled, stored, the planes' bytes between rows and between planes untouched, the cache maintenance of each
 * plane's rows. */
enum { B3A8_CPITCH = 64, B3A8_APITCH = 32, B3A8_ALPHA = 4096 + 16 * 64 }; /* plane 1 past a gap after plane 0 */
static const struct NmbSurfacePlane n12_b3a8 = {.offset = 4096, .bytes_per_row = B3A8_CPITCH, .planar = true,
                                                .has_ycbcr = true, .pixel_format = 0x62336138, .plane = 0,
                                                .width = W, .height = H, .chroma_offset = B3A8_ALPHA,
                                                .chroma_bytes_per_row = B3A8_APITCH};

static void
test_b3a8_sample(void)
{
   struct n11_frame fr;
   if (!n11_open(&fr)) {
      CHECK(false, "the frame: %s", mmd_last_error());
      n11_close(&fr);
      return;
   }
   uint8_t *mem = NULL;
   CHECK(posix_memalign((void **)&mem, 16384, 16384) == 0, "surface memory");
   memset(mem, 0xa5, 16384);
   for (unsigned y = 0; y < H; y++)
      for (unsigned x = 0; x < W; x++) {
         unsigned c[3];
         n11_codes(y * W + x, 1, c);
         const uint32_t w = n11_w30r(c[0], c[1], c[2]);
         memcpy(mem + n12_b3a8.offset + y * B3A8_CPITCH + x * 4, &w, 4);
         mem[B3A8_ALPHA + y * B3A8_APITCH + x] = (uint8_t)(y * 50 + x * 3); /* 0..249 */
      }
   NmbBuffer *sbuf = mmd_buffer_new_no_copy(fr.dev, mem, 16384, 0);
   struct NmbTextureDescriptor td = {.type = 2, .format = 550, .width = W, .height = H, .levels = 1, .samples = 1,
                                     .usage = 5};
   NmbTexture *t = sbuf ? mmd_texture_new_iosurface(sbuf, &td, &n12_b3a8) : NULL;
   CHECK(t, "RGB10A8_2P_XR10 over plane 0 of a 'b3a8' IOSurface builds: %s", mmd_last_error());
   struct NmbTextureDescriptor ttd = {.type = 2, .format = 80, .width = 32, .height = 32, .levels = 1, .samples = 1};
   NmbTexture *target = mmd_texture_new(fr.dev, &ttd);
   NmbRenderPipeline *rp = n11_pipeline(&fr, 80);
   unsigned sub = 0;
   CHECK(t && target && rp && n11_pass(&fr, rp, target, 2, 1, t, &sub), "a pass sampling it: %s", mmd_last_error());
   void *shadow = NULL;
   uint64_t sgpu = 0, spitch = 0;
   struct mm_xr_stats st = {0};
   if (t)
      mm_objects_texture_xr(t, &shadow, &sgpu, &spitch, &st);
   unsigned colour = 0, alpha = 0, alpha_one = 0;
   for (unsigned y = 0; shadow && y < H; y++)
      for (unsigned x = 0; x < W; x++) {
         unsigned c[3];
         n11_codes(y * W + x, 1, c);
         const uint16_t *px = (const uint16_t *)((const uint8_t *)shadow + y * spitch) + x * 4;
         bool ok = true;
         for (unsigned k = 0; k < 3; k++)
            ok &= n11_half_is(px[k], ((float)c[k] - 384.0f) / 510.0f);
         colour += ok;
         alpha += n11_half_is(px[3], (float)(y * 50 + x * 3) / 255.0f);
         alpha_one += px[3] == 0x3c00;
      }
   CHECK(st.loads == 1 && st.rows_converted == H, "both planes converted before the pass (%llu rows)",
         (unsigned long long)st.rows_converted);
   CHECK(colour == W * H, "plane 0: (code - 384) / 510 of each colour channel (%u of %u)", colour, W * H);
   CHECK(alpha == W * H, "plane 1: alpha byte / 255 (%u of %u)", alpha, W * H);
   CHECK(alpha_one <= 1, "twin: alpha is not BGR10_XR's 1.0 (%u pixels read 1.0)", alpha_one);
   /* another process changes only an alpha byte: the next pass converts that row */
   mem[B3A8_ALPHA + 2 * B3A8_APITCH + 4] = 255;
   CHECK(t && n11_pass(&fr, rp, target, 2, 1, t, &sub), "a second pass: %s", mmd_last_error());
   if (t)
      mm_objects_texture_xr(t, &shadow, &sgpu, &spitch, &st);
   const uint16_t *p24 = shadow ? (const uint16_t *)((const uint8_t *)shadow + 2 * spitch) + 4 * 4 : NULL;
   CHECK(p24 && p24[3] == 0x3c00 && st.rows_converted == H + 1,
         "a changed alpha byte reaches the shadow (%04x), one row converted (%llu)", p24 ? p24[3] : 0,
         (unsigned long long)st.rows_converted);
   /* the cache maintenance: each plane's rows, not the gap between them */
   struct mm_range r[2];
   const unsigned nr = t ? mm_objects_texture_xr_ranges(t, r) : 0;
   const uint64_t base = sbuf ? mmd_buffer_gpu_address(sbuf) : 0;
   CHECK(nr == 2 && r[0].gpu == base + 4096 && r[0].size == B3A8_CPITCH * H && r[1].gpu == base + B3A8_ALPHA &&
            r[1].size == B3A8_APITCH * H,
         "cache maintenance of plane 0's rows and plane 1's rows (%u ranges)", nr);
   CHECK(nr != 2 || !(r[0].gpu <= base + B3A8_ALPHA - 1 && r[0].gpu + r[0].size > base + 4096 + B3A8_CPITCH * H),
         "twin: not one range over both planes and the gap");

   /* plane 1 alone as R8Unorm (Core Animation's own reads of the alpha plane): a plain texture over its bytes */
   struct NmbSurfacePlane p1 = n12_b3a8;
   p1.plane = 1;
   p1.offset = B3A8_ALPHA;
   p1.bytes_per_row = B3A8_APITCH;
   struct NmbTextureDescriptor r8 = td;
   r8.format = 10;
   NmbTexture *a8 = sbuf ? mmd_texture_new_iosurface(sbuf, &r8, &p1) : NULL;
   uint8_t got[W] = {0};
   const uint64_t row1[6] = {0, 1, 0, W, 1, 1};
   CHECK(a8 && mmd_texture_get_bytes(a8, got, W, 0, W, row1, 0, 0) && got[0] == 50 && got[3] == 59,
         "plane 1 as R8Unorm reads the alpha plane's own bytes (%u %u): %s", got[0], got[3], mmd_last_error());
   mmd_texture_release(a8);

   /* refused by name: over plane 1, over another OSType, over a surface without a second plane, an alpha plane that
    * starts inside the colour plane or runs past the surface */
   struct NmbSurfacePlane bad = n12_b3a8;
   bad.plane = 1;
   CHECK(sbuf && !mmd_texture_new_iosurface(sbuf, &td, &bad) && strstr(mmd_last_error(), "plane 1"),
         "550 over plane 1 refused: %s", mmd_last_error());
   bad = n12_b3a8;
   bad.pixel_format = 0x34323076; /* 420v */
   CHECK(sbuf && !mmd_texture_new_iosurface(sbuf, &td, &bad) && strstr(mmd_last_error(), "'420v'"),
         "550 over a '420v' surface refused naming it: %s", mmd_last_error());
   bad = n12_b3a8;
   bad.has_ycbcr = false;
   CHECK(sbuf && !mmd_texture_new_iosurface(sbuf, &td, &bad), "550 without plane 1's facts refused");
   bad = n12_b3a8;
   bad.chroma_offset = 4096 + 2 * B3A8_CPITCH;
   CHECK(sbuf && !mmd_texture_new_iosurface(sbuf, &td, &bad) && strstr(mmd_last_error(), "overlaps"),
         "an alpha plane inside the colour plane refused: %s", mmd_last_error());
   bad = n12_b3a8;
   bad.chroma_offset = 16384 - 64;
   CHECK(sbuf && !mmd_texture_new_iosurface(sbuf, &td, &bad), "an alpha plane past the surface refused");
   CHECK(sbuf && !mmd_texture_new_on_buffer(sbuf, &td, 0, 64, true) && strstr(mmd_last_error(), "two-plane"),
         "550 over a buffer (no alpha plane) refused by name: %s", mmd_last_error());

   mmd_render_pipeline_release(rp);
   mmd_texture_release(target);
   mmd_texture_release(t);
   mmd_buffer_release(sbuf);
   free(mem);
   n11_close(&fr);
}

/* Rendered into: after a storing pass both planes hold the shadow's values -- colour codes as BGR10_XR's, bits 30-31
 * zero; alpha round(a * 255) of a clamped to [0, 1] -- the bytes past each row and between the planes untouched; a
 * load-and-store round-trips every byte; 551 (sRGB) keeps alpha linear. */
static void
test_b3a8_store(void)
{
   struct n11_frame fr;
   if (!n11_open(&fr)) {
      CHECK(false, "the frame: %s", mmd_last_error());
      n11_close(&fr);
      return;
   }
   static const uint64_t fmts[2] = {550, 551};
   NmbRenderPipeline *rp = n11_pipeline(&fr, 550);
   CHECK(rp, "a pipeline for RGB10A8_2P_XR10: %s", mmd_last_error());
   for (unsigned f = 0; f < 2; f++) {
      uint8_t *mem = NULL;
      CHECK(posix_memalign((void **)&mem, 16384, 16384) == 0, "surface memory");
      memset(mem, 0xa5, 16384);
      NmbBuffer *sbuf = mmd_buffer_new_no_copy(fr.dev, mem, 16384, 0);
      struct NmbTextureDescriptor td = {.type = 2, .format = fmts[f], .width = W, .height = H, .levels = 1,
                                        .samples = 1, .usage = 5};
      NmbTexture *t = sbuf ? mmd_texture_new_iosurface(sbuf, &td, &n12_b3a8) : NULL;
      void *shadow = NULL;
      uint64_t sgpu = 0, spitch = 0;
      struct mm_xr_stats st = {0};
      if (t)
         mm_objects_texture_xr(t, &shadow, &sgpu, &spitch, &st);
      static const uint16_t av[] = {0x0000, 0x3c00, 0x3800 /* 0.5 */, 0xbc00 /* -1 */, 0x4000 /* 2 */, 0x2c00 /* 1/16 */};
      for (unsigned y = 0; shadow && y < H; y++)
         for (unsigned x = 0; x < W; x++) {
            uint16_t *px = (uint16_t *)((uint8_t *)shadow + y * spitch) + x * 4;
            px[0] = 0x3800; /* 0.5 */
            px[1] = 0x0000;
            px[2] = 0x3c00;
            px[3] = av[(y * W + x) % 6];
         }
      unsigned sub = 0;
      CHECK(t && rp && n11_pass(&fr, rp, t, 0, 1, NULL, &sub), "format %llu: a pass storing it: %s",
            (unsigned long long)fmts[f], mmd_last_error());
      static const uint8_t want_a[] = {0, 255, 128, 0, 255, 16};
      unsigned colour = 0, alpha = 0, pad = 0, gap = 0;
      for (unsigned y = 0; y < H; y++) {
         for (unsigned x = 0; x < W; x++) {
            uint32_t w;
            memcpy(&w, mem + n12_b3a8.offset + y * B3A8_CPITCH + x * 4, 4);
            const unsigned r = (w >> 20) & 1023, g = (w >> 10) & 1023, b = w & 1023;
            colour += (w >> 30) == 0 && g == 384 && b == 894 && (f ? r > 639 : r == 639); /* sRGB 0.5 encodes higher */
            alpha += mem[B3A8_ALPHA + y * B3A8_APITCH + x] == want_a[(y * W + x) % 6];
         }
         for (unsigned b = W * 4; b < B3A8_CPITCH; b++)
            pad += mem[n12_b3a8.offset + y * B3A8_CPITCH + b] == 0xa5;
         for (unsigned b = W; b < B3A8_APITCH; b++)
            pad += mem[B3A8_ALPHA + y * B3A8_APITCH + b] == 0xa5;
      }
      for (unsigned b = n12_b3a8.offset + H * B3A8_CPITCH; b < B3A8_ALPHA; b++)
         gap += mem[b] == 0xa5;
      CHECK(colour == W * H, "format %llu: plane 0's colour words (%u of %u)", (unsigned long long)fmts[f], colour,
            W * H);
      CHECK(alpha == W * H, "format %llu: plane 1's alpha bytes, round(a * 255) clamped, linear (%u of %u)",
            (unsigned long long)fmts[f], alpha, W * H);
      CHECK(pad == (B3A8_CPITCH - W * 4 + B3A8_APITCH - W) * H && gap == B3A8_ALPHA - 4096 - H * B3A8_CPITCH,
            "the rows' padding and the gap between the planes untouched (%u, %u)", pad, gap);
      CHECK(mem[n12_b3a8.offset + W * 4] == 0xa5 && mem[B3A8_ALPHA + W] == 0xa5,
            "twin: the store wrote no wider than the texture's rows");
      /* load and store: every byte of both planes round-trips */
      for (unsigned i = 0; i < H * B3A8_APITCH; i++)
         if (i % B3A8_APITCH < W)
            mem[B3A8_ALPHA + i] = (uint8_t)(i * 13 + 7);
      uint8_t before[16384];
      memcpy(before, mem, 16384);
      CHECK(t && n11_pass(&fr, rp, t, 1, 1, NULL, &sub) && !memcmp(before, mem, 16384),
            "format %llu: loaded and stored, both planes round-trip byte for byte", (unsigned long long)fmts[f]);
      mmd_texture_release(t);
      mmd_buffer_release(sbuf);
      free(mem);
   }
   mmd_render_pipeline_release(rp);
   n11_close(&fr);
}

void
mm_test_n12_planes(void)
{
   test_b3a8_sample();
   test_b3a8_store();
}
