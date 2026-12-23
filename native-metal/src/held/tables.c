/* SPDX-License-Identifier: MIT */
/* What the GPU's conversions look numbers up in, and what is made of it once a device. */
#include "device/device.h"
#include "held/held.h"

/* ---- G1: the held formats' conversions as GPU passes (held/conv.h) ------------------------------------------------
 *
 * An XR or YCbCr texture's shadow is the content while its command buffer runs: a pass that reads it gets a load pass
 * before it (the planes into the shadow), unless an earlier pass of the same command buffer loaded or rendered it; a
 * pass that writes it owes a store, one pass (two for subsampled chroma) at the command buffer's end. The passes are
 * the command buffer's own, chained with the rest in one segment: no CPU conversion, no wait, no synced command
 * buffer, no cache maintenance of the shadow (the driver's memory, which only the GPU touches). The planes are
 * textures of integer formats over the surface's pages, rendered and read as any IOSurface texture is.
 *
 * MM_CPU_SHADOWS=1 (mm_cpu_shadows) keeps the CPU path of N11-N13 (mo_xr_pass) for A/B; so does a texture whose
 * planes the GPU cannot take as linear images (counted: mm_conv_counts). */

int mm_cpu_shadows = -1;
uint64_t mo_conv_n_loads, mo_conv_n_stores, mo_conv_n_cpu;

void
mm_conv_counts(uint64_t *loads, uint64_t *stores, uint64_t *cpu_fallbacks)
{
   *loads = __atomic_load_n(&mo_conv_n_loads, __ATOMIC_RELAXED);
   *stores = __atomic_load_n(&mo_conv_n_stores, __ATOMIC_RELAXED);
   *cpu_fallbacks = __atomic_load_n(&mo_conv_n_cpu, __ATOMIC_RELAXED);
}

bool
mo_conv_on(void)
{
   int v = __atomic_load_n(&mm_cpu_shadows, __ATOMIC_RELAXED);
   if (v < 0) {
      const char *s = getenv("MM_CPU_SHADOWS");
      v = s && atoi(s) ? 1 : 0;
      __atomic_store_n(&mm_cpu_shadows, v, __ATOMIC_RELAXED);
      mm_log(MM_DRIVER ": held-format conversions %s", v ? "on the CPU (MM_CPU_SHADOWS=1)" : "as GPU passes (G1)");
   }
   return v == 0;
}

void
mm_conv_lut_fill(uint16_t *a)
{
   pthread_once(&mo_xr_tables_once, mo_xr_tables_make);
   pthread_once(&mo_ycc_tables_once, mo_ycc_tables_make);
#define ROW(r) (a + (size_t)(r) * MM_CONV_LUT_W)
   memset(a, 0, (size_t)MM_CONV_LUT_W * MM_CONV_LUT_H * sizeof(uint16_t));
   for (unsigned k = 0; k < 3; k++) {
      memcpy(ROW(MM_LUT_XR_HALF + 4 * k), mo_xr_tables.to_half[k], sizeof(mo_xr_tables.to_half[k]));
      memcpy(ROW(MM_LUT_XR_CODE + 256 * k), mo_xr_tables.to_code[k], sizeof(mo_xr_tables.to_code[k]));
   }
   for (unsigned k = 0; k < 2; k++) {
      memcpy(ROW(MM_LUT_X6_HALF + 4 * k), mo_xr_tables.x6_to_half[k], sizeof(mo_xr_tables.x6_to_half[k]));
      memcpy(ROW(MM_LUT_X6_CODE + 256 * k), mo_xr_tables.to_x6[k], sizeof(mo_xr_tables.to_x6[k]));
   }
   memcpy(ROW(MM_LUT_A8_HALF), mo_xr_tables.a8_to_half, sizeof(mo_xr_tables.a8_to_half));
   for (unsigned h = 0; h < 65536; h++) {
      const float v = mo_half_to_float((uint16_t)h);
      const double c = v != v ? 0.0 : (double)(v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v);
      ROW(MM_LUT_HALF_A8)[h] = mo_xr_tables.half_to_a8[h];
      ROW(MM_LUT_GRID)[h] = (uint16_t)mo_ycc_grid(v);
      ROW(MM_LUT_CODE8)[h] = v != v ? 0 : (uint16_t)floor(c * 255 + 0.5); /* mo_ycc_store's MO_YCC_CODES */
      ROW(MM_LUT_CODE10)[h] = v != v ? 0 : (uint16_t)floor(c * 1023 + 0.5);
   }
   /* the shadow's half of each step of a YCbCr format's grid (mo_texture_new_ycc's to_half), the sRGB one through
    * mo_ycc_srgb_step */
   for (unsigned i = 0; i <= 2048; i++)
      ROW(MM_LUT_DEN2048)[i] = mo_half_from_float((float)((double)i / 2048));
   for (unsigned q = 0; q <= 8192; q++)
      ROW(MM_LUT_SRGB)[q] = mo_half_from_float((float)((double)mo_ycc_srgb_step(q) / 8192));
   for (unsigned i = 0; i <= 255; i++)
      ROW(MM_LUT_DEN255)[i] = mo_half_from_float((float)((double)i / 255));
   for (unsigned i = 0; i <= 1023; i++)
      ROW(MM_LUT_DEN1023)[i] = mo_half_from_float((float)((double)i / 1023));
#undef ROW
}

void
mo_conv_dev_destroy(NmbDevice *d)
{
   struct mo_conv_dev *g = d->conv;
   if (!g)
      return;
   for (unsigned i = 0; i < g->nr_rp; i++)
      mmd_render_pipeline_release(g->rp[i].rp);
   mmd_texture_release(g->lut);
   mmd_sampler_release(g->smp);
   pthread_mutex_destroy(&g->lock);
   free(g);
   d->conv = NULL;
}

struct mo_conv_dev *
mo_conv_dev_get(NmbDevice *d)
{
   static pthread_mutex_t make_lock = PTHREAD_MUTEX_INITIALIZER;
   pthread_mutex_lock(&make_lock);
   struct mo_conv_dev *g = d->conv;
   if (!g && (g = calloc(1, sizeof(*g)))) {
      pthread_mutex_init(&g->lock, NULL);
      g->vs = (NmbFunction){.kind = MM_VS_POS_UV, .type = 1};
      const struct NmbTextureDescriptor ld = {.type = 2, .format = 23 /* R16Uint */, .width = MM_CONV_LUT_W,
                                              .height = MM_CONV_LUT_H, .depth = 1, .levels = 1, .samples = 1,
                                              .array_length = 1, .usage = 1 /* shader read */};
      uint16_t *a = malloc((size_t)MM_CONV_LUT_W * MM_CONV_LUT_H * sizeof(uint16_t));
      g->lut = a ? mmd_texture_new(d, &ld) : NULL;
      const uint64_t region[6] = {0, 0, 0, MM_CONV_LUT_W, MM_CONV_LUT_H, 1};
      if (g->lut) {
         mm_conv_lut_fill(a);
         if (!mmd_texture_replace(g->lut, region, 0, 0, a, MM_CONV_LUT_W * sizeof(uint16_t), 0,
                                  (uint64_t)MM_CONV_LUT_W * MM_CONV_LUT_H * sizeof(uint16_t))) {
            mmd_texture_release(g->lut);
            g->lut = NULL;
         }
      }
      free(a);
      const struct NmbSamplerDescriptor sd = {.min_filter = 0, .mag_filter = 0, .normalized = 1, .lod_max = 1000};
      g->smp = mmd_sampler_new(d, &sd);
      g->failed = !g->lut || !g->smp;
      if (g->failed)
         mm_log(MM_DRIVER ": G1: no conversion atlas (%s): held-format conversions stay on the CPU", mm_last_error());
      d->conv = g;
   }
   pthread_mutex_unlock(&make_lock);
   return g && !g->failed ? g : NULL;
}

NmbRenderPipeline *
mo_conv_pipeline(NmbDevice *d, struct mo_conv_dev *g, const struct mm_conv_key *key)
{
   pthread_mutex_lock(&g->lock);
   NmbRenderPipeline *rp = NULL;
   for (unsigned i = 0; i < g->nr_rp && !rp; i++)
      if (!memcmp(&g->rp[i].key, key, sizeof(*key)))
         rp = g->rp[i].rp;
   if (!rp && g->nr_rp < sizeof(g->rp) / sizeof(g->rp[0])) {
      struct NmbRenderPipelineDescriptor *pd = calloc(1, sizeof(*pd));
      NmbFunction fs = {.kind = MM_FS_CONVERT, .type = 2, .conv = key};
      uint64_t formats[2];
      const unsigned n = mm_conv_targets(key, formats);
      if (pd && n) {
         pd->vertex = &g->vs;
         pd->fragment = &fs;
         for (unsigned i = 0; i < n; i++)
            pd->colors[i] = (struct NmbColorAttachment){.format = formats[i], .write_mask = 0xf};
         pd->vertex_inputs = 1;
         pd->attributes[0] = (struct NmbVertexAttribute){29, 0, 30}; /* float2 position */
         pd->attributes[1] = (struct NmbVertexAttribute){29, 8, 30}; /* float2 (the vertex function's uv, unread) */
         pd->layouts[30] = (struct NmbVertexLayout){16, 1, 1};
         rp = mmd_render_pipeline_new(d, pd);
         if (!rp)
            mm_log(MM_DRIVER ": G1: no conversion pipeline (kind %u): %s", key->kind, mm_last_error());
      }
      free(pd);
      if (rp) {
         g->rp[g->nr_rp].key = *key;
         g->rp[g->nr_rp++].rp = rp;
      }
   }
   pthread_mutex_unlock(&g->lock);
   return rp;
}
