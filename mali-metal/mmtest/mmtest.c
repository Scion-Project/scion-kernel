/* SPDX-License-Identifier: MIT */
/*
 * mmtest: the M1 test of the native Metal driver, a command-line program that opens the device itself (no process is
 * switched to the native driver). It goes through the same calls the frontend makes (the mmd_* ABI).
 *
 *   mmtest [--backend panfrost|fake] device
 *   mmtest [--backend ...] clear W H R G B A [out.bgra]      clear a W x H BGRA8 target and read it back
 *   mmtest [--backend ...] [--cache DIR] [--builtin|--m2] triangle W H [out.bgra]
 *                                                            one textured triangle over the clear colour
 *   mmtest --reference triangle W H out.bgra                 the CPU's picture of the same (no GPU), for comparison
 *
 * The triangle's shaders are Metal's: mm_tri_vs and mm_tri_fs (mali-metal/shaders/mm_tri_*.ll, AIR assembled at build time),
 * through the AIR front end and Mesa's Bifrost compiler in this process; --cache DIR keeps the binaries in
 * DIR/mali-metal (a second run takes them from there), --builtin uses the nir_builder versions of M0 instead.
 * --m2 draws the same picture the way backboardd's passes draw: mm_tint_vs/mm_tint_fs read constant buffers (an offset
 * of 0 by setVertexBytes:, a tint of 1 from a buffer), the triangle is an indexed draw with a base vertex (behind a
 * junk vertex), and back faces are culled with Metal's default clockwise front -- the triangle is clockwise on the
 * target, so a wrong winding loses the whole triangle.
 *
 * The target is a no-copy buffer over 16 KiB aligned memory, as an IOSurface arrives. The triangle covers the target's
 * upper-left half: corners (0,0), (W,0), (0,H) in pixels, so with W = 2H no pixel centre lies on an edge and the
 * rasterisation rule does not matter; its texture is the 64x64 pattern of the host tests, sampled nearest, (u,v) =
 * (x/W, y/H), so no sample lands on a texel boundary either. The GPU's picture therefore has to match the CPU's
 * exactly. With --backend fake nothing executes: the program only proves the encoding path on the host.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mali_metal.h"
#include "mm_tri_air.h"
#include "mmd_abi.h"

static bool use_builtin, use_m2;

enum { FMT_RGBA8 = 70, FMT_BGRA8 = 80, LOAD_CLEAR = 2, STORE_STORE = 1, PRIM_TRIANGLE = 3, FLOAT2 = 29 };

struct target {
   void *mem;
   NmbBuffer *buf;
   NmbTexture *tex;
   uint32_t w, h, pitch;
};

static uint32_t
pattern(unsigned i)
{
   return 0xff000000u | (i * 2654435761u >> 8); /* RGBA8 in memory: R in the low byte */
}

static uint8_t
unorm8(double v)
{
   v = v < 0 ? 0 : v > 1 ? 1 : v;
   return (uint8_t)(v * 255.0 + 0.5);
}

/* A BGRA8 pixel as a little-endian word, from an RGBA8 one. */
static uint32_t
rgba_to_bgra(uint32_t p)
{
   return (p & 0xff00ff00u) | ((p & 0xff) << 16) | ((p >> 16) & 0xff);
}

static uint32_t
clear_word(const double c[4])
{
   return (uint32_t)unorm8(c[3]) << 24 | (uint32_t)unorm8(c[0]) << 16 | (uint32_t)unorm8(c[1]) << 8 | unorm8(c[2]);
}

/* The CPU's triangle: inside strictly (no centre is on an edge), the nearest texel of the pattern. */
static void
reference(uint32_t *out, uint32_t w, uint32_t h, uint32_t pitch_px, uint32_t clear)
{
   for (uint32_t y = 0; y < h; y++) {
      for (uint32_t x = 0; x < w; x++) {
         const double cx = x + 0.5, cy = y + 0.5;
         uint32_t v = clear;
         if (cx / w + cy / h < 1.0) {
            const unsigned tu = (unsigned)(cx / w * 64), tv = (unsigned)(cy / h * 64);
            v = rgba_to_bgra(pattern(tv * 64 + tu));
         }
         out[y * pitch_px + x] = v;
      }
   }
}

static bool
write_file(const char *path, const uint32_t *px, uint32_t w, uint32_t h, uint32_t pitch_px)
{
   FILE *f = fopen(path, "wb");
   if (!f)
      return false;
   bool ok = true;
   for (uint32_t y = 0; y < h && ok; y++)
      ok = fwrite(px + (size_t)y * pitch_px, 4, w, f) == w;
   return fclose(f) == 0 && ok;
}

static bool
target_new(NmbDevice *dev, uint32_t w, uint32_t h, struct target *t)
{
   memset(t, 0, sizeof(*t));
   t->w = w;
   t->h = h;
   t->pitch = (uint32_t)mmd_device_linear_bytes_per_row(dev, FMT_BGRA8, w);
   const size_t size = ((size_t)t->pitch * h + 16383) & ~(size_t)16383;
   if (posix_memalign(&t->mem, 16384, size) != 0)
      return false;
   memset(t->mem, 0x5a, size); /* not the clear colour: an unwritten pixel shows */
   t->buf = mmd_buffer_new_no_copy(dev, t->mem, size, 0);
   struct NmbTextureDescriptor td = {.type = 2, .format = FMT_BGRA8, .width = w, .height = h, .levels = 1, .samples = 1};
   t->tex = t->buf ? mmd_texture_new_on_buffer(t->buf, &td, 0, t->pitch, true) : NULL;
   return t->tex != NULL;
}

static void
target_free(struct target *t)
{
   mmd_texture_release(t->tex);
   mmd_buffer_release(t->buf);
   free(t->mem);
}

/* Commits, waits; 0 when the command buffer completed, 1 when it faulted or failed. */
static int
run(NmbCommandBuffer *cb)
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

static unsigned
count_differ(const uint32_t *a, const uint32_t *b, uint32_t w, uint32_t h, uint32_t pitch_px)
{
   unsigned n = 0;
   for (uint32_t y = 0; y < h; y++)
      for (uint32_t x = 0; x < w; x++)
         n += a[y * pitch_px + x] != b[y * pitch_px + x];
   return n;
}

static int
cmd_device(NmbDevice *dev)
{
   char name[96];
   const struct mm_gpu *g = mm_objects_gpu(dev);
   mmd_device_name(dev, name, sizeof(name));
   printf("mali-metal: device %s, gpu_id 0x%08llx, tiler levels %u\n", name, (unsigned long long)g->gpu_id,
          (g->tiler_features >> 8) & 0xf);
   return 0;
}

static int
cmd_clear(NmbDevice *dev, NmbQueue *q, uint32_t w, uint32_t h, const double c[4], const char *out, bool fake)
{
   struct target t;
   if (!target_new(dev, w, h, &t)) {
      fprintf(stderr, "mali-metal: target: %s\n", mmd_last_error());
      return 1;
   }
   NmbCommandBuffer *cb = mmd_command_buffer_new(q);
   struct NmbRenderPassDescriptor pass = {.width = w, .height = h};
   pass.colors[0] = (struct NmbPassAttachment){.texture = t.tex, .load = LOAD_CLEAR, .store = STORE_STORE};
   memcpy(pass.colors[0].clear, c, sizeof(pass.colors[0].clear));
   NmbEncoder *enc = mmd_render_encoder_new(cb, &pass);
   int faults = !enc || !mmd_encoder_end(enc);
   if (faults)
      fprintf(stderr, "mali-metal: encoder: %s\n", mmd_last_error());
   else
      faults = run(cb);
   const uint32_t want = clear_word(c), *px = t.mem;
   unsigned good = 0;
   for (uint32_t y = 0; y < h; y++)
      for (uint32_t x = 0; x < w; x++)
         good += px[y * (t.pitch / 4) + x] == want;
   printf("mali-metal: clear %ux%u BGRA8: %u/%u pixels 0x%08x (bytes B G R A = %02x %02x %02x %02x)%s\n", w, h, good,
          w * h, want, want & 0xff, (want >> 8) & 0xff, (want >> 16) & 0xff, want >> 24,
          fake ? " (fake GPU: nothing executes)" : "");
   printf("mali-metal: faults %d\n", faults);
   if (out && !write_file(out, px, w, h, t.pitch / 4))
      fprintf(stderr, "mali-metal: cannot write %s\n", out);
   mmd_command_buffer_release(cb);
   target_free(&t);
   return faults || (!fake && good != w * h);
}

static int
cmd_triangle(NmbDevice *dev, NmbQueue *q, uint32_t w, uint32_t h, const char *out, bool fake)
{
   static const double clear[4] = {0.25, 0.5, 0.75, 1};
   int rc = 1;
   struct target t;
   uint32_t *tex_px = malloc(64 * 64 * 4), *want = NULL;
   NmbBuffer *vbo = NULL;
   NmbTexture *tex = NULL;
   NmbSampler *smp = NULL;
   NmbLibrary *lib = NULL, *lib2 = NULL;
   NmbFunction *vs = NULL, *fs = NULL;
   NmbRenderPipeline *rp = NULL;
   NmbCommandBuffer *cb = NULL;

   if (!tex_px || !target_new(dev, w, h, &t)) {
      fprintf(stderr, "mali-metal: target: %s\n", mmd_last_error());
      free(tex_px);
      return 1;
   }
   /* Metal's clip space: y up; the target's pixels: y down. --m2: behind a junk vertex its draw skips by base vertex 1,
    * then the indices 0 1 2, then the tint (1,1,1,1) at offset 16. */
   const float v[] = {-1, 1, 0, 0, 1, 1, 1, 0, -1, -1, 0, 1};
   float v2[4 + 12 + 4 + 4];
   const float junk[4] = {9, 9, 9, 9}, one[4] = {1, 1, 1, 1};
   memcpy(v2, junk, sizeof(junk));
   memcpy(v2 + 4, v, sizeof(v));
   memcpy(v2 + 16, junk, sizeof(junk));
   memcpy(v2 + 20, one, sizeof(one));
   const uint16_t indices[4] = {0, 1, 2, 0};
   NmbBuffer *ibo = use_m2 ? mmd_buffer_new(dev, sizeof(indices), 0, indices) : NULL;
   vbo = use_m2 ? mmd_buffer_new(dev, sizeof(v2), 0, v2) : mmd_buffer_new(dev, sizeof(v), 0, v);
   for (unsigned i = 0; i < 64 * 64; i++)
      tex_px[i] = pattern(i);
   struct NmbTextureDescriptor tt = {.type = 2, .format = FMT_RGBA8, .width = 64, .height = 64, .levels = 1, .samples = 1};
   tex = mmd_texture_new(dev, &tt);
   const uint64_t region[6] = {0, 0, 0, 64, 64, 1};
   struct NmbSamplerDescriptor sd = {.min_filter = 0, .mag_filter = 0, .normalized = 1, .lod_max = 1000};
   smp = mmd_sampler_new(dev, &sd);
   if (use_builtin) {
      lib = mmd_library_new(dev, MM_BUILTIN_LIBRARY, strlen(MM_BUILTIN_LIBRARY), false);
      vs = lib ? mmd_function_new(lib, "mm_vs_pos_uv") : NULL;
      fs = lib ? mmd_function_new(lib, "mm_fs_textured") : NULL;
   } else if (use_m2) {
      lib = mmd_library_new(dev, mm_tint_vs_bc, mm_tint_vs_bc_size, true);
      lib2 = mmd_library_new(dev, mm_tint_fs_bc, mm_tint_fs_bc_size, true);
      vs = lib ? mmd_function_new(lib, "mm_tint_vs") : NULL;
      fs = lib2 ? mmd_function_new(lib2, "mm_tint_fs") : NULL;
   } else {
      /* two bare AIR modules, one function each */
      lib = mmd_library_new(dev, mm_tri_vs_bc, mm_tri_vs_bc_size, true);
      lib2 = mmd_library_new(dev, mm_tri_fs_bc, mm_tri_fs_bc_size, true);
      vs = lib ? mmd_function_new(lib, "mm_tri_vs") : NULL;
      fs = lib2 ? mmd_function_new(lib2, "mm_tri_fs") : NULL;
   }
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   if (rpd && vs && fs) {
      rpd->vertex = vs;
      rpd->fragment = fs;
      rpd->colors[0] = (struct NmbColorAttachment){.format = FMT_BGRA8, .write_mask = 0xf};
      rpd->vertex_inputs = 1;
      rpd->attributes[0] = (struct NmbVertexAttribute){FLOAT2, 0, 0};
      rpd->attributes[1] = (struct NmbVertexAttribute){FLOAT2, 8, 0};
      rpd->layouts[0] = (struct NmbVertexLayout){16, 1, 1};
      rp = mmd_render_pipeline_new(dev, rpd);
   }
   if (rp) {
      unsigned compiled, hits, stores;
      mm_objects_shader_stats(dev, &compiled, &hits, &stores);
      printf("mali-metal: shaders %s: %u compiled, %u from the cache, %u stored\n",
             use_builtin ? "built-in (nir_builder)" : use_m2 ? "AIR (mm_tint_vs, mm_tint_fs)" : "AIR (mm_tri_vs, mm_tri_fs)",
             compiled, hits, stores);
   }
   free(rpd);
   if (!vbo || (use_m2 && !ibo) || !tex || !mmd_texture_replace(tex, region, 0, 0, tex_px, 256, 0, 64 * 64 * 4) || !smp || !rp) {
      fprintf(stderr, "mali-metal: setup: %s\n", mmd_last_error());
      goto out;
   }

   cb = mmd_command_buffer_new(q);
   struct NmbRenderPassDescriptor pass = {.width = w, .height = h};
   pass.colors[0] = (struct NmbPassAttachment){.texture = t.tex, .load = LOAD_CLEAR, .store = STORE_STORE};
   memcpy(pass.colors[0].clear, clear, sizeof(clear));
   NmbEncoder *enc = mmd_render_encoder_new(cb, &pass);
   const double vp[6] = {0, 0, w, h, 0, 1};
   int faults = !enc || !mmd_render_set_pipeline(enc, rp) || !mmd_encoder_set_buffer(enc, 1, vbo, 0, 0) ||
                !mmd_encoder_set_texture(enc, 2, tex, 0) || !mmd_encoder_set_sampler(enc, 2, smp, 0) ||
                !mmd_render_set_viewport(enc, vp);
   if (!faults && use_m2) {
      static const float offset[2] = {0, 0};
      faults = !mmd_encoder_set_bytes(enc, 1, offset, sizeof(offset), 1) ||
               !mmd_encoder_set_buffer(enc, 2, vbo, sizeof(float) * 20, 0) ||
               !mmd_render_set_raster(enc, 2 /* back */, 0 /* clockwise */, 0) ||
               !mmd_render_draw_indexed(enc, PRIM_TRIANGLE, 3, 0, ibo, 0, 1, 1, 0);
   } else if (!faults) {
      faults = !mmd_render_draw(enc, PRIM_TRIANGLE, 0, 3, 1, 0);
   }
   faults = faults || !mmd_encoder_end(enc);
   if (faults)
      fprintf(stderr, "mali-metal: encoding: %s\n", mmd_last_error());
   else
      faults = run(cb);

   want = malloc((size_t)t.pitch * h);
   if (!want)
      goto out;
   reference(want, w, h, t.pitch / 4, clear_word(clear));
   const unsigned differ = count_differ(want, t.mem, w, h, t.pitch / 4);
   printf("mali-metal: triangle %ux%u: %u pixels differ from the host reference%s\n", w, h, differ,
          fake ? " (fake GPU: nothing executes)" : "");
   printf("mali-metal: faults %d\n", faults);
   if (out && !write_file(out, t.mem, w, h, t.pitch / 4))
      fprintf(stderr, "mali-metal: cannot write %s\n", out);
   rc = faults || (!fake && differ != 0);
out:
   mmd_command_buffer_release(cb);
   mmd_render_pipeline_release(rp);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_library_release(lib);
   mmd_library_release(lib2);
   mmd_sampler_release(smp);
   mmd_texture_release(tex);
   mmd_buffer_release(vbo);
   mmd_buffer_release(ibo);
   target_free(&t);
   free(want);
   free(tex_px);
   return rc;
}

static int
usage(void)
{
   fprintf(stderr, "usage: mmtest [--backend panfrost|fake] device\n"
                   "       mmtest [--backend panfrost|fake] clear W H R G B A [out.bgra]\n"
                   "       mmtest [--backend panfrost|fake] [--cache DIR] [--builtin|--m2] triangle W H [out.bgra]\n"
                   "       mmtest --reference triangle W H out.bgra\n");
   return 2;
}

static bool
dims(const char *ws, const char *hs, uint32_t *w, uint32_t *h)
{
   *w = (uint32_t)strtoul(ws, NULL, 0);
   *h = (uint32_t)strtoul(hs, NULL, 0);
   return *w >= 1 && *h >= 1 && *w <= 4096 && *h <= 4096;
}

int
main(int argc, char **argv)
{
   const char *backend = "panfrost", *cache = NULL;
   bool ref = false;
   int i = 1;
   for (; i < argc && argv[i][0] == '-'; i++) {
      if (strcmp(argv[i], "--backend") == 0 && i + 1 < argc)
         backend = argv[++i];
      else if (strcmp(argv[i], "--reference") == 0)
         ref = true;
      else if (strcmp(argv[i], "--cache") == 0 && i + 1 < argc)
         cache = argv[++i];
      else if (strcmp(argv[i], "--builtin") == 0)
         use_builtin = true;
      else if (strcmp(argv[i], "--m2") == 0)
         use_m2 = true;
      else
         return usage();
   }
   if (i >= argc)
      return usage();
   if (use_builtin && use_m2)
      return usage(); /* the built-in shaders read no constant buffers */
   const char *cmd = argv[i++];
   const int left = argc - i;
   uint32_t w = 0, h = 0;

   if (ref) {
      if (strcmp(cmd, "triangle") != 0 || left != 3 || !dims(argv[i], argv[i + 1], &w, &h))
         return usage();
      static const double clear[4] = {0.25, 0.5, 0.75, 1};
      uint32_t *px = malloc((size_t)w * h * 4);
      if (!px)
         return 1;
      reference(px, w, h, w, clear_word(clear));
      const bool ok = write_file(argv[i + 2], px, w, h, w);
      free(px);
      printf("mali-metal: reference triangle %ux%u written to %s\n", w, h, argv[i + 2]);
      return ok ? 0 : 1;
   }

   NmbDevice *dev = mmd_device_open(backend, cache);
   if (!dev) {
      fprintf(stderr, "mali-metal: no device: %s\n", mmd_last_error());
      return 1;
   }
   NmbQueue *q = mmd_queue_new(dev);
   const bool fake = strcmp(backend, "fake") == 0;
   int rc;
   if (strcmp(cmd, "device") == 0 && left == 0) {
      rc = cmd_device(dev);
   } else if (strcmp(cmd, "clear") == 0 && (left == 6 || left == 7) && dims(argv[i], argv[i + 1], &w, &h)) {
      const double c[4] = {atof(argv[i + 2]), atof(argv[i + 3]), atof(argv[i + 4]), atof(argv[i + 5])};
      rc = cmd_clear(dev, q, w, h, c, left == 7 ? argv[i + 6] : NULL, fake);
   } else if (strcmp(cmd, "triangle") == 0 && (left == 2 || left == 3) && dims(argv[i], argv[i + 1], &w, &h)) {
      rc = cmd_triangle(dev, q, w, h, left == 3 ? argv[i + 2] : NULL, fake);
   } else {
      rc = usage();
   }
   mmd_queue_release(q);
   mmd_device_release(dev);
   return rc;
}
