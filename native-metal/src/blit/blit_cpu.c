/* SPDX-License-Identifier: MIT */
/* Blits by the CPU. */
#include "device/device.h"
#include "texture/texture.h"
#include "blit/blit.h"

static float mo_srgb_lut[256];
static pthread_once_t mo_srgb_once = PTHREAD_ONCE_INIT;

static void
mo_srgb_init(void)
{
   for (unsigned i = 0; i < 256; i++) {
      const float c = (float)i / 255.0f;
      mo_srgb_lut[i] = c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
   }
}

static uint8_t
mo_srgb_encode(float l)
{
   const float c = l <= 0.0031308f ? l * 12.92f : 1.055f * powf(l, 1.0f / 2.4f) - 0.055f;
   const float v = c * 255.0f + 0.5f;
   return v <= 0 ? 0 : v >= 255 ? 255 : (uint8_t)v;
}

/* Level l + 1 from level l: the mean of each 2x2 block (a 1-texel edge, where a size is odd or 1, is clamped). */
static void
mo_mipmap_level(uint8_t *base, const NmbTexture *t, unsigned level, unsigned channels, bool srgb)
{
   uint32_t sw, sh, dw, dh, sp, dp;
   uint64_t so, dof;
   mo_texture_level(t, level, &sw, &sh, &so, &sp);
   mo_texture_level(t, level + 1, &dw, &dh, &dof, &dp);
   for (uint32_t y = 0; y < dh; y++) {
      const uint32_t y0 = y * 2 < sh ? y * 2 : sh - 1, y1 = y * 2 + 1 < sh ? y * 2 + 1 : y0;
      const uint8_t *r0 = base + so + (uint64_t)y0 * sp, *r1 = base + so + (uint64_t)y1 * sp;
      uint8_t *d = base + dof + (uint64_t)y * dp;
      for (uint32_t x = 0; x < dw; x++) {
         const uint32_t x0 = x * 2 < sw ? x * 2 : sw - 1, x1 = x * 2 + 1 < sw ? x * 2 + 1 : x0;
         for (unsigned c = 0; c < channels; c++) {
            const uint8_t a = r0[x0 * channels + c], b = r0[x1 * channels + c], p = r1[x0 * channels + c],
                          q = r1[x1 * channels + c];
            /* alpha (the 4th channel) is linear in sRGB formats */
            if (srgb && !(channels == 4 && c == 3))
               d[x * channels + c] = mo_srgb_encode(
                  (mo_srgb_lut[a] + mo_srgb_lut[b] + mo_srgb_lut[p] + mo_srgb_lut[q]) * 0.25f);
            else
               d[x * channels + c] = (uint8_t)((a + b + p + q + 2) >> 2);
         }
      }
   }
}

/* What the processors wrote or are about to read of imported memory: cleaned and invalidated (the pages are
 * cacheable and the Mali does not snoop them). Memory the driver allocated needs nothing. */
static void
mo_blit_sync(NmbDevice *d, const struct mm_bo *bo)
{
   struct mm_gpu *gpu = d->gpu;
   if (!bo || !bo->imported || !gpu->sync_by_caller || !gpu->ops->sync)
      return;
   const struct mm_range r = {.gpu = bo->gpu, .size = bo->size, .written = true};
   gpu->ops->sync(gpu->impl, &r, 1);
}

static const struct mm_bo *
mo_texture_bo(const NmbTexture *t)
{
   if (!t)
      return NULL;
   if (t->of)
      return mo_texture_bo(t->of);
   return t->on ? &t->on->bo : &t->bo;
}

bool
mo_blit_run(NmbDevice *d, const struct mmd_blit_op *op)
{
   const double t0 = mo_now();
   const struct mm_bo *in[2] = {op->sb ? &op->sb->bo : NULL, mo_texture_bo(op->st)};
   const struct mm_bo *out[2] = {op->db ? &op->db->bo : NULL, mo_texture_bo(op->dt)};
   for (unsigned i = 0; i < 2; i++) {
      mo_blit_sync(d, in[i]);
      mo_blit_sync(d, out[i]);
   }
   uint32_t w, h, ld, sp = 0, dp = 0;
   uint64_t so = 0, dof = 0, szs = 0, dzs = 0;
   const uint8_t *src = NULL;
   uint8_t *dst = NULL;
   uint64_t bpp = 0;
   uint32_t bw = 1, bh = 1; /* the texture's texel block: 1x1, or a compressed one's (one format on both sides) */
   switch (op->kind) {
   case MMD_BLIT_COPY_BUFFER:
      memmove(mo_buffer_cpu(op->db) + op->dof, mo_buffer_cpu(op->sb) + op->so, op->size);
      break;
   case MMD_BLIT_FILL:
      memset(mo_buffer_cpu(op->db) + op->dof, op->value, op->size);
      break;
   case MMD_BLIT_COPY_TEXTURE:
   case MMD_BLIT_BUFFER_TO_TEXTURE:
   case MMD_BLIT_TEXTURE_TO_BUFFER:
      if (op->st) {
         mo_texture_level(op->st, op->sl, &w, &h, &so, &sp);
         mm_image_level_3d(op->st->image, (unsigned)op->sl, &ld, &szs);
         bpp = mo_block(mo_texture_format(op->st), &bw, &bh);
         src = mo_texture_cpu(op->st) + so + op->sz * szs + op->sy / bh * sp;
         src += op->sx / bw * bpp;
      } else {
         src = mo_buffer_cpu(op->sb) + op->so;
         sp = 0;
         szs = op->bpi;
      }
      if (op->dt) {
         mo_texture_level(op->dt, op->dl, &w, &h, &dof, &dp);
         mm_image_level_3d(op->dt->image, (unsigned)op->dl, &ld, &dzs);
         bpp = mo_block(mo_texture_format(op->dt), &bw, &bh);
         dst = mo_texture_cpu(op->dt) + dof + op->dz * dzs + op->dy / bh * dp;
         dst += op->dx / bw * bpp;
      } else {
         dst = mo_buffer_cpu(op->db) + op->dof;
         dzs = op->bpi;
      }
      /* z slices: a 3D texture's surface stride, a buffer's bytes per image (one slice elsewhere: depth 1) */
      for (uint64_t z = 0; z < (op->d ? op->d : 1); z++)
         for (uint64_t r = 0; r < (op->h + bh - 1) / bh; r++) /* rows of blocks */
            memmove(dst + z * dzs + r * (op->dt ? dp : op->bpr), src + z * szs + r * (op->st ? sp : op->bpr),
                    (op->w + bw - 1) / bw * bpp);
      break;
   case MMD_BLIT_MIPMAPS: {
      unsigned channels;
      bool srgb;
      if (mo_mipmap_format(mo_texture_format(op->dt), &channels, &srgb)) {
         /* 8-bit unorm and sRGB: integer means, sRGB through a table (exact, and the common case) */
         pthread_once(&mo_srgb_once, mo_srgb_init);
         for (unsigned l = 0; l + 1 < op->dt->desc.levels; l++)
            mo_mipmap_level(mo_texture_cpu(op->dt), op->dt, l, channels, srgb);
         break;
      }
      /* every other filterable format (BGR5A1, RGBA16Float, RGB10A2, RG11B10Float, ...): through floats */
      uint8_t *base = mo_texture_cpu(op->dt);
      for (unsigned l = 0; l + 1 < op->dt->desc.levels; l++) {
         uint32_t sw, sh, dw, dh, sp, dp;
         uint64_t so, dof;
         mo_texture_level(op->dt, l, &sw, &sh, &so, &sp);
         mo_texture_level(op->dt, l + 1, &dw, &dh, &dof, &dp);
         mm_mipmap_level_cpu(mo_texture_format(op->dt), base + so, sw, sh, sp, base + dof, dw, dh, dp);
      }
      break;
   }
   }
   for (unsigned i = 0; i < 2; i++)
      mo_blit_sync(d, out[i]);
   static const char *const kinds[] = {"blit copy buffer", "blit fill", "blit copy texture", "blit buffer to texture",
                                       "blit texture to buffer", "blit mipmaps"};
   const NmbTexture *tex = op->dt ? op->dt : op->st;
   uint64_t bytes = op->size;
   if (op->kind == MMD_BLIT_MIPMAPS && op->dt)
      bytes = op->dt->desc.width * op->dt->desc.height * 4;
   else if (op->kind >= MMD_BLIT_COPY_TEXTURE && op->kind <= MMD_BLIT_TEXTURE_TO_BUFFER)
      bytes = (op->w + bw - 1) / bw * bpp * ((op->h + bh - 1) / bh) * (op->d ? op->d : 1);
   mo_cpu_note(MO_CPU_BLIT, t0, bytes, kinds[op->kind], tex ? tex->desc.width : op->size, tex ? tex->desc.height : 1,
               tex ? tex->desc.format : 0);
   return true;
}
