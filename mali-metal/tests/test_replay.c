/* SPDX-License-Identifier: MIT */
/*
 * backboardd's heavy frame replayed through the Metal ABI on the fake GPU: one command buffer of the 15 render encoders
 * docs/ios27/GPU-PASSES.md §1 read from the pass log on phone 2 (targets, sizes, formats, attachments, loads and
 * stores, draw counts, what each samples, blending), with our own AIR shaders standing in for CoreAnimation's (the
 * same interface shapes: a textured quad, a function writing colours 0 and 1 like the *S1* pipelines, one reading
 * [[color(1)]] like *_IsrcM1). Every encoder the driver takes is decoded by pandecode from the submission; one it
 * refuses must name the reason, and the set of refusals is the per-frame coverage NATIVE-METAL.md §8.2 states.
 */
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mm_test.h"
#include "mm_tri_air.h"
#include "mmd_abi.h"

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif
#ifndef MAX2
#define MAX2(a, b) ((a) > (b) ? (a) : (b))
#endif

enum { FMT_BGRA8 = 80, FMT_RGBA16F = 115, FMT_R32F = 55 };
enum { STAGE_VERTEX = 1, STAGE_FRAGMENT = 2 };
enum { LOAD_DONT_CARE = 0, LOAD_LOAD = 1, LOAD_CLEAR = 2, STORE_DONT_CARE = 0, STORE_STORE = 1 };
enum { PRIM_TRIANGLE_STRIP = 4 };

/* What a pass draws with: a textured quad blended or not, a quad writing colour 0 and colour 1, one reading colour 1. */
enum draw_kind { COPY, OVER, MRT, FETCH };

/* The sampled source of a pass: the drawable, the wallpaper, or the target of an earlier pass (by encoder number). */
enum { SRC_DRAWABLE = -1, SRC_WALLPAPER = -2, SRC_ICONS = -3 };

struct pass {
   const char *name;
   unsigned w, h, levels, level; /* a private target: its size, levels, the level drawn; 0x0: the drawable */
   int target_of;                 /* a later pass drawing into an earlier pass's target (e7-e11): its encoder, or -1 */
   unsigned draws;
   int src;
   enum draw_kind kinds[3]; /* cycled over the draws */
};

/* GPU-PASSES.md §1, a heavy frame: e0-e4 a small blurred element, e5 the wallpaper into the drawable, e6-e11 the
 * glass backdrop (a copy of the drawable, then a downsample into each level of a 5-level target), e12 the page,
 * e13 the dock's backdrop (a copy of the drawable), e14 the dock. e12 and e14 at their measured minimum draws. */
static const struct pass frame[15] = {
   {"e0", 168, 76, 1, 0, -1, 1, SRC_DRAWABLE, {COPY}},
   {"e1", 46, 22, 1, 0, -1, 1, 0, {COPY}},
   {"e2", 60, 36, 1, 0, -1, 2, 1, {COPY}},
   {"e3", 60, 36, 1, 0, -1, 2, 2, {COPY}},
   {"e4", 222, 130, 1, 0, -1, 1, 3, {COPY}},
   {"e5", 0, 0, 0, 0, -1, 3, SRC_WALLPAPER, {COPY, OVER, OVER}},
   {"e6", 414, 404, 1, 0, -1, 1, SRC_DRAWABLE, {COPY}},
   {"e7", 480, 464, 5, 0, -1, 1, 6, {COPY}},
   {"e8", 0, 0, 0, 1, 7, 1, 7, {COPY}},
   {"e9", 0, 0, 0, 2, 7, 1, 7, {COPY}},
   {"e10", 0, 0, 0, 3, 7, 1, 7, {COPY}},
   {"e11", 0, 0, 0, 4, 7, 1, 7, {COPY}},
   {"e12", 0, 0, 0, 0, -1, 51, SRC_ICONS, {OVER, MRT, FETCH}},
   {"e13", 174, 174, 1, 0, -1, 1, SRC_DRAWABLE, {COPY}},
   {"e14", 0, 0, 0, 0, -1, 35, 13, {OVER, MRT, FETCH}},
};

static double
replay_now_us(void)
{
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   return ts.tv_sec * 1e6 + ts.tv_nsec * 1e-3;
}

static NmbRenderPipeline *
pipeline(NmbDevice *dev, NmbFunction *vs, NmbFunction *fs, bool drawable, bool over)
{
   struct NmbRenderPipelineDescriptor *d = calloc(1, sizeof(*d));
   d->vertex = vs;
   d->fragment = fs;
   d->colors[0] = (struct NmbColorAttachment){.format = FMT_BGRA8, .write_mask = 0xf};
   if (over) /* CoreAnimation's premultiplied over: one, one minus source alpha */
      d->colors[0] = (struct NmbColorAttachment){.format = FMT_BGRA8, .write_mask = 0xf, .blending = 1, .source_rgb = 1,
                                                 .destination_rgb = 5, .source_alpha = 1, .destination_alpha = 5};
   if (drawable) {
      d->colors[1] = (struct NmbColorAttachment){.format = FMT_RGBA16F, .write_mask = 0xf};
      d->colors[2] = (struct NmbColorAttachment){.format = FMT_R32F, .write_mask = 0xf};
   }
   d->vertex_inputs = 1;
   d->attributes[0] = (struct NmbVertexAttribute){29, 0, 30};
   d->attributes[1] = (struct NmbVertexAttribute){29, 8, 30};
   d->layouts[30] = (struct NmbVertexLayout){16, 1, 1};
   NmbRenderPipeline *p = mmd_render_pipeline_new(dev, d);
   CHECK(p, "replay pipeline (%s, %s): %s", drawable ? "drawable" : "private", over ? "over" : "opaque", mmd_last_error());
   free(d);
   return p;
}

void
mm_test_replay(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   CHECK(dev, "device: %s", mmd_last_error());
   if (!dev)
      return;

   /* The drawable: 828x1702 BGRA8 over an IOSurface (the frontend's import), colours 1 and 2 memoryless. */
   const unsigned DW = 828, DH = 1702;
   const uint64_t row = mmd_device_linear_bytes_per_row(dev, FMT_BGRA8, DW);
   const size_t surface_size = (size_t)((row * DH + 16383) & ~16383ull);
   void *surface = NULL;
   CHECK(posix_memalign(&surface, 16384, surface_size) == 0, "drawable memory");
   NmbBuffer *sbuf = mmd_buffer_new_no_copy(dev, surface, surface_size, 0);
   struct NmbTextureDescriptor td = {.type = 2, .format = FMT_BGRA8, .width = DW, .height = DH, .levels = 1, .samples = 1,
                                     .usage = 5};
   const struct NmbSurfacePlane plane = {.offset = 0, .bytes_per_row = row};
   NmbTexture *drawable = sbuf ? mmd_texture_new_iosurface(sbuf, &td, &plane) : NULL;
   struct NmbTextureDescriptor md = td;
   md.format = FMT_RGBA16F;
   md.options = 3 << 4; /* MTLStorageModeMemoryless */
   md.usage = 4;
   NmbTexture *color1 = mmd_texture_new(dev, &md);
   md.format = FMT_R32F;
   NmbTexture *color2 = mmd_texture_new(dev, &md);
   /* the wallpaper: 920x1208 BGRA8 over a buffer, one level; an icon atlas */
   const uint64_t wrow = mmd_device_linear_bytes_per_row(dev, FMT_BGRA8, 920);
   NmbBuffer *wbuf = mmd_buffer_new(dev, wrow * 1208, 0, NULL);
   struct NmbTextureDescriptor wd = {.type = 2, .format = FMT_BGRA8, .width = 920, .height = 1208, .levels = 1, .samples = 1};
   NmbTexture *wallpaper = wbuf ? mmd_texture_new_on_buffer(wbuf, &wd, 0, wrow, false) : NULL;
   struct NmbTextureDescriptor id = {.type = 2, .format = FMT_BGRA8, .width = 512, .height = 512, .levels = 1, .samples = 1};
   NmbTexture *icons = mmd_texture_new(dev, &id);
   CHECK(drawable && color1 && color2 && wallpaper && icons, "the frame's textures: %s", mmd_last_error());

   struct NmbSamplerDescriptor sd = {.min_filter = 1, .mag_filter = 1, .normalized = 1, .lod_max = 1000};
   NmbSampler *linear = mmd_sampler_new(dev, &sd);

   NmbLibrary *vl = mmd_library_new(dev, mm_tri_vs_bc, mm_tri_vs_bc_size, true);
   NmbLibrary *tl = mmd_library_new(dev, mm_tri_fs_bc, mm_tri_fs_bc_size, true);
   NmbLibrary *ml = mmd_library_new(dev, mm_mrt_fs_bc, mm_mrt_fs_bc_size, true);
   NmbLibrary *fl = mmd_library_new(dev, mm_fetch_fs_bc, mm_fetch_fs_bc_size, true);
   NmbFunction *vs = vl ? mmd_function_new(vl, "mm_tri_vs") : NULL;
   NmbFunction *tfs = tl ? mmd_function_new(tl, "mm_tri_fs") : NULL;
   NmbFunction *mfs = ml ? mmd_function_new(ml, "mm_mrt_fs") : NULL;
   NmbFunction *ffs = fl ? mmd_function_new(fl, "mm_fetch_fs") : NULL;
   CHECK(vs && tfs && mfs && ffs, "the stand-in functions: %s", mmd_last_error());
   if (!drawable || !color1 || !color2 || !wallpaper || !icons || !linear || !vs || !tfs || !mfs || !ffs)
      goto out;

   NmbRenderPipeline *pp[2][4] = {{0}}; /* [drawable][kind] */
   pp[0][COPY] = pipeline(dev, vs, tfs, false, false);
   pp[0][OVER] = pipeline(dev, vs, tfs, false, true);
   pp[1][COPY] = pipeline(dev, vs, tfs, true, false);
   pp[1][OVER] = pipeline(dev, vs, tfs, true, true);
   pp[1][MRT] = pipeline(dev, vs, mfs, true, false);
   pp[1][FETCH] = pipeline(dev, vs, ffs, true, false);

   /* N11: the frame four times, as a steady stream of frames: after the first (warm-up), its passes make no kernel
    * buffer (N10.2 on the phone: 1807 creates of 366 us per 10 s, each pass creating and closing its descriptor
    * buffers); they take the buffers of the frame before, which its command buffer gave back on completion. */
   struct mm_bo_cache_stats bc[5] = {{0}};
   mm_objects_bo_cache_stats(dev, &bc[0]);
   for (unsigned fr = 0; fr < 4; fr++) {
      NmbTexture *targets[15] = {0};
      NmbQueue *q = mmd_queue_new(dev);
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      const unsigned subs0 = mm_objects_fake_gpu(dev) ? mm_objects_fake_gpu(dev)->nr_submits : 0;
      const float quad[] = {-1, -1, 0, 1, 1, -1, 1, 1, -1, 1, 0, 0, 1, 1, 1, 0};
      unsigned encoded = 0, draws = 0;
      double draw_us = 0, end_us = 0;
      char refused[512] = "";
      for (unsigned e = 0; e < ARRAY_SIZE(frame); e++) {
         const struct pass *ps = &frame[e];
         const bool on_drawable = !ps->w && ps->target_of < 0;
         NmbTexture *target = on_drawable ? drawable : ps->target_of >= 0 ? targets[ps->target_of] : NULL;
         if (!on_drawable && ps->target_of < 0) {
            struct NmbTextureDescriptor pd = {.type = 2, .format = FMT_BGRA8, .width = ps->w, .height = ps->h,
                                              .levels = ps->levels, .samples = 1, .usage = 5, .options = 2 << 4 /* private */};
            target = targets[e] = mmd_texture_new(dev, &pd);
            if (!target) {
               snprintf(refused + strlen(refused), sizeof(refused) - strlen(refused), "%s%s (%s)", *refused ? "; " : "",
                        ps->name, mmd_last_error());
               continue;
            }
         } else if (ps->target_of >= 0) {
            targets[e] = target;
         }
         if (!target) {
            snprintf(refused + strlen(refused), sizeof(refused) - strlen(refused), "%s%s (its target was refused)",
                     *refused ? "; " : "", ps->name);
            continue;
         }
         struct NmbTextureDescriptor tdesc;
         mmd_texture_describe(target, &tdesc);
         const unsigned w = (unsigned)MAX2(tdesc.width >> ps->level, 1), h = (unsigned)MAX2(tdesc.height >> ps->level, 1);
         struct NmbRenderPassDescriptor *rp = calloc(1, sizeof(*rp));
         rp->width = w;
         rp->height = h;
         if (on_drawable) {
            rp->colors[0] = (struct NmbPassAttachment){.texture = drawable, .load = LOAD_LOAD, .store = STORE_STORE};
            rp->colors[1] = (struct NmbPassAttachment){.texture = color1, .load = LOAD_DONT_CARE, .store = STORE_DONT_CARE};
            rp->colors[2] = (struct NmbPassAttachment){.texture = color2, .load = LOAD_DONT_CARE, .store = STORE_DONT_CARE};
         } else {
            rp->colors[0] = (struct NmbPassAttachment){.texture = target, .level = ps->level, .load = LOAD_DONT_CARE,
                                                       .store = STORE_STORE};
         }
         NmbEncoder *enc = mmd_render_encoder_new(cb, rp);
         free(rp);
         if (!enc) {
            snprintf(refused + strlen(refused), sizeof(refused) - strlen(refused), "%s%s (%s)", *refused ? "; " : "",
                     ps->name, mmd_last_error());
            continue;
         }
         NmbTexture *src = ps->src == SRC_DRAWABLE ? drawable : ps->src == SRC_WALLPAPER ? wallpaper
                           : ps->src == SRC_ICONS ? icons : targets[ps->src];
         NmbTexture *level_src = NULL;
         if (ps->target_of >= 0 && src) {
            /* the downsample into level n reads level n-1: a view of it (CoreAnimation samples with no mip filter) */
            const uint64_t lv[2] = {ps->level - 1, 1}, sl[2] = {0, 1};
            src = level_src = mmd_texture_new_view(src, FMT_BGRA8, 2, lv, sl, false);
         }
         const double vp[6] = {0, 0, w, h, 0, 1};
         bool ok = src != NULL;
         const double d0 = replay_now_us();
         for (unsigned i = 0; ok && i < ps->draws; i++) {
            const enum draw_kind k = ps->kinds[i % 3] ? ps->kinds[i % 3] : ps->kinds[0];
            ok = mmd_render_set_pipeline(enc, pp[on_drawable][k]) && mmd_render_set_viewport(enc, vp) &&
                 mmd_encoder_set_bytes(enc, STAGE_VERTEX, quad, sizeof(quad), 30);
            if (ok && k != MRT && k != FETCH)
               ok = mmd_encoder_set_texture(enc, STAGE_FRAGMENT, src, 0) && mmd_encoder_set_sampler(enc, STAGE_FRAGMENT, linear, 0);
            ok = ok && mmd_render_draw(enc, PRIM_TRIANGLE_STRIP, 0, 4, 1, 0);
            draws += ok;
         }
         draw_us += replay_now_us() - d0;
         mmd_texture_release(level_src); /* each draw copied its descriptor (the surfaces stay in the device pool) */
         if (!ok) {
            snprintf(refused + strlen(refused), sizeof(refused) - strlen(refused), "%s%s draw (%s)", *refused ? "; " : "",
                     ps->name, mmd_last_error());
            mmd_encoder_discard(enc);
            continue;
         }
         const double e0 = replay_now_us();
         CHECK(mmd_encoder_end(enc), "%s end: %s", ps->name, mmd_last_error());
         end_us += replay_now_us() - e0;
         encoded++;
      }
      CHECK(mmd_command_buffer_commit(cb), "commit: %s", mmd_last_error());
      CHECK(mmd_command_buffer_wait(cb, 5000) == 0 && mmd_command_buffer_status(cb) == 4, "the frame completed (status %llu)",
            (unsigned long long)mmd_command_buffer_status(cb));
      struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
      unsigned clean = 0;
      for (unsigned i = subs0; f && i < f->nr_submits; i++) { /* this frame's (the log keeps the last 64) */
         const struct mm_fake_submit *sub = &f->submits[i % MM_FAKE_MAX_SUBMITS];
         char *text = NULL;
         bool a = !sub->vtc_jc || mm_test_decode(f, sub->vtc_jc, &text);
         free(text);
         text = NULL;
         bool b = mm_test_decode(f, sub->frag_jc, &text);
         CHECK(a && b, "replay submission %u decodes clean:\n%s", i, text ? text : "");
         free(text);
         clean += a && b;
      }
      if (fr == 0)
         printf("mali-metal: replay of backboardd's heavy frame: %u of 15 encoders encoded (%u draws), %u submissions decoded "
             "clean%s%s\n", encoded, draws, clean, *refused ? "; refused: " : "", refused);
      /* The CPU cost of encoding on this host and build (the sanitizers' build is several times an -O2 one): each draw's
       * calls (pipeline, viewport, vertex bytes, texture, sampler, draw) and each pass's end (its job chains). */
      if (draws && encoded && fr == 3) /* the last frame's: the warm one */
         printf("mali-metal: replay encode cost: %.1f us a draw (its state and the draw), %.1f us a pass end; %.2f ms the "
                "frame's draws and ends\n", draw_us / draws, end_us / encoded, (draw_us + end_us) / 1000);
      /* The coverage today (NATIVE-METAL.md §8.2): every pass of the frame, e8-e11 rendering into a level of e7's target
       * and sampling a view of the level before. */
      CHECK(encoded == 15 && draws == 103 && clean == encoded && !*refused, "replay coverage: %u encoders, %u draws",
            encoded, draws);
      mmd_command_buffer_release(cb);
      mmd_queue_release(q);
      for (unsigned e = 0; e < ARRAY_SIZE(frame); e++) {
         if (targets[e] && frame[e].target_of < 0)
            mmd_texture_release(targets[e]);
      }
      mm_objects_bo_cache_stats(dev, &bc[fr + 1]);
   }
   printf("mali-metal: replay, pass buffers created by frame: %llu %llu %llu %llu (taken from the cache: %llu %llu %llu "
          "%llu; %llu bytes kept)\n",
          (unsigned long long)(bc[1].creates - bc[0].creates), (unsigned long long)(bc[2].creates - bc[1].creates),
          (unsigned long long)(bc[3].creates - bc[2].creates), (unsigned long long)(bc[4].creates - bc[3].creates),
          (unsigned long long)(bc[1].reuses - bc[0].reuses), (unsigned long long)(bc[2].reuses - bc[1].reuses),
          (unsigned long long)(bc[3].reuses - bc[2].reuses), (unsigned long long)(bc[4].reuses - bc[3].reuses),
          (unsigned long long)bc[4].bytes);
   CHECK(bc[1].creates > bc[0].creates && bc[4].creates == bc[2].creates && bc[4].reuses > bc[2].reuses,
         "steady state: frame 1 makes its pass buffers (%llu), frames 3 and 4 make none (%llu) and reuse (%llu)",
         (unsigned long long)(bc[1].creates - bc[0].creates), (unsigned long long)(bc[4].creates - bc[2].creates),
         (unsigned long long)(bc[4].reuses - bc[2].reuses));
   for (unsigned a = 0; a < 2; a++)
      for (unsigned k = 0; k < 4; k++)
         if (pp[a][k])
            mmd_render_pipeline_release(pp[a][k]);
out:
   mmd_function_release(vs);
   mmd_function_release(tfs);
   mmd_function_release(mfs);
   mmd_function_release(ffs);
   mmd_library_release(vl);
   mmd_library_release(tl);
   mmd_library_release(ml);
   mmd_library_release(fl);
   mmd_sampler_release(linear);
   mmd_texture_release(icons);
   mmd_texture_release(wallpaper);
   mmd_texture_release(color1);
   mmd_texture_release(color2);
   mmd_texture_release(drawable);
   mmd_buffer_release(wbuf);
   mmd_buffer_release(sbuf);
   mmd_device_release(dev);
   free(surface);
}
