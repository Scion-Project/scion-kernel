/* SPDX-License-Identifier: MIT */
/* Blits as passes of the GPU. */
#include "held/held.h"
#include "queue/queue.h"
#include "blit/blit.h"
#include "mmt_tables.h"

/* ---- P7: blits as GPU passes ------------------------------------------------------------------------------------
 *
 * A blit on the CPU (mo_blit_run) splits its command buffer: the command buffer runs synced (it waits for every
 * earlier one, then for each pass before the blit), and the copy reads the source through the driver's write-combined
 * mapping (about 25 MB/s on the phone: some 200 ms for a full-screen texture). A texture copy and a mipmap chain the
 * GPU can do are made here, when their blit encoder ends, into ordinary passes: the built-in textured quad
 * (mm_vs_pos_uv, mm_fs_textured) drawn into the destination level, sampling the source level with a sampler whose
 * level range is that one level. The command buffer then has one GPU segment, no CPU wait and no CPU read.
 *
 *   - a copy: same format both sides, a colour format the GPU renders and filters, not sRGB or snorm (the round trip
 *     through floats is exact for unorm, float and packed float formats only), 2D, one sample, not the same level of
 *     one texture, neither side a shadowed XR or YCbCr texture; nearest sampling at the texels' centres. A copy that
 *     covers the whole destination level does not load it.
 *   - mipmaps: a 2D colour texture of a format the GPU renders and filters (sRGB included: it filters in linear and
 *     encodes on store, as Metal's does); each level from the one above, bilinear at the centre of each 2x2 block.
 *
 * Every other blit stays on the CPU at its place. mm_gpu_blit_mutation (tests): 1 keeps every blit on the CPU. */
unsigned mm_gpu_blit_mutation;
/* The fake GPU decodes passes and runs no shader: a blit made a pass there would leave its destination unwritten, and
 * the tests that read a blit's result back (test_m3, test_n71) compare it with the CPU's. There blits stay on the CPU
 * unless a test that checks the passes themselves (test_n11_xr's P7) sets this. */
unsigned mm_gpu_blit_on_fake;

struct mo_gpu_blit {
   pthread_mutex_t lock;
   bool failed;
   NmbLibrary *lib;
   NmbFunction *vs, *fs;
   NmbSampler *nearest[16], *linear[16];
   struct {
      uint64_t format;
      NmbRenderPipeline *rp;
   } rp[32];
   unsigned nr_rp;
};

void
mo_gpu_blit_destroy(NmbDevice *d)
{
   struct mo_gpu_blit *g = d->gpu_blit;
   if (!g)
      return;
   for (unsigned i = 0; i < g->nr_rp; i++)
      mmd_render_pipeline_release(g->rp[i].rp);
   for (unsigned i = 0; i < 16; i++) {
      mmd_sampler_release(g->nearest[i]);
      mmd_sampler_release(g->linear[i]);
   }
   mmd_function_release(g->vs);
   mmd_function_release(g->fs);
   mmd_library_release(g->lib);
   pthread_mutex_destroy(&g->lock);
   free(g);
   d->gpu_blit = NULL;
}

/* The pipeline for FORMAT and the sampler for LEVEL (linear or nearest), made at first use; false when the GPU
 * cannot (the caller keeps the blit on the CPU). Refusals made here are not the caller's: the last error is kept. */
static bool
mo_gpu_blit_state(NmbDevice *d, uint64_t format, unsigned level, bool linear, NmbRenderPipeline **rp,
                  NmbSampler **smp)
{
   static pthread_mutex_t make_lock = PTHREAD_MUTEX_INITIALIZER;
   pthread_mutex_lock(&make_lock);
   if (!d->gpu_blit) {
      struct mo_gpu_blit *g = calloc(1, sizeof(*g));
      if (g) {
         pthread_mutex_init(&g->lock, NULL);
         g->lib = mmd_library_new(d, mmd_builtin_magic, sizeof(mmd_builtin_magic) - 1, false);
         g->vs = g->lib ? mmd_function_new(g->lib, "mm_vs_pos_uv") : NULL;
         g->fs = g->lib ? mmd_function_new(g->lib, "mm_fs_textured") : NULL;
         g->failed = !g->vs || !g->fs;
      }
      d->gpu_blit = g;
   }
   pthread_mutex_unlock(&make_lock);
   struct mo_gpu_blit *g = d->gpu_blit;
   if (!g || g->failed || level >= 16)
      return false;
   pthread_mutex_lock(&g->lock);
   *rp = NULL;
   for (unsigned i = 0; i < g->nr_rp; i++)
      if (g->rp[i].format == format)
         *rp = g->rp[i].rp;
   if (!*rp && g->nr_rp < 32) {
      struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
      if (rpd) {
         rpd->vertex = g->vs;
         rpd->fragment = g->fs;
         rpd->colors[0] = (struct NmbColorAttachment){.format = format, .write_mask = 0xf};
         rpd->vertex_inputs = 1;
         rpd->attributes[0] = (struct NmbVertexAttribute){29, 0, 30}; /* float2 position */
         rpd->attributes[1] = (struct NmbVertexAttribute){29, 8, 30}; /* float2 texture coordinate */
         rpd->layouts[30] = (struct NmbVertexLayout){16, 1, 1};
         *rp = mmd_render_pipeline_new(d, rpd);
         free(rpd);
      }
      if (*rp) {
         g->rp[g->nr_rp].format = format;
         g->rp[g->nr_rp++].rp = *rp;
      }
   }
   NmbSampler **slot = linear ? &g->linear[level] : &g->nearest[level];
   if (!*slot) {
      const struct NmbSamplerDescriptor sd = {.min_filter = linear, .mag_filter = linear, .mip_filter = 1,
                                              .normalized = 1, .lod_min = (float)level, .lod_max = (float)level};
      *slot = mmd_sampler_new(d, &sd);
   }
   *smp = *slot;
   const bool ok = *rp && *smp;
   pthread_mutex_unlock(&g->lock);
   return ok;
}

/* A colour format the GPU renders into and filters, one plane, uncompressed, not held as another */
static bool
mo_gpu_blit_format(uint64_t format, bool copy)
{
   struct mmt_pixel_format_info fi;
   if (format > UINT32_MAX || !mmt_pixel_format((uint32_t)format, &fi) || !fi.supported || !fi.render_target ||
       !fi.texturable || !fi.linear_filter || fi.depth_stencil || fi.block_w != 1 || fi.block_h != 1 ||
       fi.planes != 1 || fi.held_as_rgba16f || mo_held_format(format) != format)
      return false;
   /* a copy is bytes: through floats only where every code comes back as itself (not sRGB, not snorm's two -1s) */
   static const uint64_t snorm[] = {12, 22, 32, 62, 72, 112};
   if (copy) {
      if (fi.srgb)
         return false;
      for (unsigned i = 0; i < sizeof(snorm) / sizeof(snorm[0]); i++)
         if (format == snorm[i])
            return false;
   }
   return true;
}

/* One pass: the region (w x h at dx, dy) of DST's level DL drawn from SRC's level SL at (sx, sy), nearest or (a
 * mipmap level) bilinear. */
static bool
mo_gpu_blit_pass(NmbCommandBuffer *cb, NmbTexture *dst, unsigned dl, uint64_t dx, uint64_t dy, uint64_t w, uint64_t h,
                 NmbTexture *src, unsigned sl, uint64_t sx, uint64_t sy, uint64_t sw_region, uint64_t sh_region,
                 bool linear)
{
   NmbDevice *d = cb->queue->device;
   NmbRenderPipeline *rp;
   NmbSampler *smp;
   uint32_t dlw, dlh, slw, slh, pitch;
   uint64_t off;
   if (!mo_texture_level(dst, dl, &dlw, &dlh, &off, &pitch) || !mo_texture_level(src, sl, &slw, &slh, &off, &pitch) ||
       !mo_gpu_blit_state(d, dst->desc.format, sl, linear, &rp, &smp))
      return false;
   const bool whole = dx == 0 && dy == 0 && w == dlw && h == dlh;
   struct NmbRenderPassDescriptor *pd = calloc(1, sizeof(*pd));
   if (!pd)
      return false;
   pd->colors[0] = (struct NmbPassAttachment){.texture = dst, .level = dl, .load = whole ? 0 : 1, .store = 1};
   pd->width = dlw;
   pd->height = dlh;
   NmbEncoder *e = mmd_render_encoder_new(cb, pd);
   free(pd);
   if (!e)
      return false;
   const float u0 = (float)sx / slw, v0 = (float)sy / slh, u1 = (float)(sx + sw_region) / slw,
               v1 = (float)(sy + sh_region) / slh;
   const float quad[16] = {-1, -1, u0, v1, 1, -1, u1, v1, -1, 1, u0, v0, 1, 1, u1, v0};
   const double vp[6] = {(double)dx, (double)dy, (double)w, (double)h, 0.0, 1.0};
   const uint64_t sc[4] = {dx, dy, w, h};
   const bool ok = mmd_render_set_pipeline(e, rp) && mmd_encoder_set_bytes(e, 1, quad, sizeof(quad), 30) &&
                   mmd_encoder_set_texture(e, 2, src, 0) && mmd_encoder_set_sampler(e, 2, smp, 0) &&
                   mmd_render_set_viewport(e, vp) && mmd_render_set_scissor(e, sc) &&
                   mmd_render_draw(e, 4 /* triangle strip */, 0, 4, 1, 0);
   if (!ok) {
      mmd_encoder_discard(e);
      return false;
   }
   return mmd_encoder_end(e);
}

/* The passes for one blit, or false (nothing made: the blit stays on the CPU) */
static bool
mo_gpu_blit_op(NmbCommandBuffer *cb, const struct mmd_blit_op *op, unsigned *passes)
{
   *passes = 0;
   if (op->kind == MMD_BLIT_COPY_TEXTURE) {
      NmbTexture *st = op->st, *dt = op->dt;
      if (!st || !dt || mo_xr_root(st) || mo_xr_root(dt) || st->desc.format != dt->desc.format ||
          !mo_gpu_blit_format(dt->desc.format, true) || st->desc.type != 2 || dt->desc.type != 2 ||
          st->desc.samples > 1 || dt->desc.samples > 1 || op->sz || op->dz || op->d > 1 || !op->w || !op->h ||
          !mo_texture_cpu(dt) || (mo_texture_owner(st) == mo_texture_owner(dt) && op->sl + st->first_level ==
                                  op->dl + dt->first_level))
         return false;
      if (!mo_gpu_blit_pass(cb, dt, (unsigned)op->dl, op->dx, op->dy, op->w, op->h, st, (unsigned)op->sl, op->sx,
                            op->sy, op->w, op->h, false))
         return false;
      *passes = 1;
      return true;
   }
   if (op->kind == MMD_BLIT_MIPMAPS) {
      NmbTexture *t = op->dt;
      if (!t || mo_xr_root(t) || t->desc.type != 2 || t->desc.samples > 1 || t->desc.levels < 2 ||
          !mo_gpu_blit_format(t->desc.format, false) || !mo_texture_cpu(t))
         return false;
      for (unsigned l = 0; l + 1 < t->desc.levels; l++) {
         uint32_t w, h, sw, sh, pitch;
         uint64_t off;
         if (!mo_texture_level(t, l + 1, &w, &h, &off, &pitch) || !mo_texture_level(t, l, &sw, &sh, &off, &pitch))
            return false;
         if (!mo_gpu_blit_pass(cb, t, l + 1, 0, 0, w, h, t, l, 0, 0, sw, sh, true))
            return false; /* the levels made are made again on the CPU, after them */
         ++*passes;
      }
      return true;
   }
   return false;
}

/* At the end of a blit encoder: its blits from FIRST on, each made passes where the GPU can, the rest left on the CPU
 * at the place they now take (after any pass made before them). */
void
mo_blits_to_gpu(NmbCommandBuffer *cb, unsigned first)
{
   if (mm_gpu_blit_mutation == 1 || (cb->queue->device->fake && !mm_gpu_blit_on_fake))
      return;
   unsigned keep = first;
   const unsigned n = cb->nr_blits;
   for (unsigned i = first; i < n; i++) {
      struct mmd_blit_op op = cb->blits[i];
      unsigned passes = 0;
      const bool gpu = mo_gpu_blit_op(cb, &op, &passes);
      if (passes) {
         pthread_mutex_lock(&mo_cpu.lock);
         mo_cpu.gpu_blits += gpu;
         mo_cpu.gpu_passes += passes;
         pthread_mutex_unlock(&mo_cpu.lock);
      }
      if (gpu)
         continue;
      op.at = cb->nr_passes;
      cb->blits[keep++] = op;
   }
   cb->nr_blits = keep;
   mm_set_error("%s", "");
}

uint64_t
mm_objects_texture_base(const NmbTexture *t)
{
   return t ? t->base : 0;
}
