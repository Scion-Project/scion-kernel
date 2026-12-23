/* SPDX-License-Identifier: MIT */
/* Blits by the CPU. */
#include "device/device.h"
#include "texture/order.h"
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

/* A level from the one above it: the mean of each 2x2 block (a 1-texel edge, where a size is odd or 1, is clamped). */
static void
mo_mipmap_level(const struct mo_level *from, const struct mo_level *to, unsigned channels, bool srgb)
{
   const uint32_t sw = from->width, sh = from->height, dw = to->width, dh = to->height, sp = from->pitch, dp = to->pitch;
   for (uint32_t y = 0; y < dh; y++) {
      const uint32_t y0 = y * 2 < sh ? y * 2 : sh - 1, y1 = y * 2 + 1 < sh ? y * 2 + 1 : y0;
      const uint8_t *r0 = from->texels + (uint64_t)y0 * sp, *r1 = from->texels + (uint64_t)y1 * sp;
      uint8_t *d = to->texels + (uint64_t)y * dp;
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

/* Every level of a texture from its first. 8-bit unorm and sRGB: integer means, sRGB through a table (exact, and the
 * common case); every other filterable format (BGR5A1, RGBA16Float, RGB10A2, RG11B10Float, ...): through floats. */
static void
mo_mipmaps(const NmbTexture *t)
{
   unsigned channels;
   bool srgb;
   const bool bytes = mo_mipmap_format(mo_texture_format(t), &channels, &srgb);
   struct mo_level from, to;
   if (bytes)
      pthread_once(&mo_srgb_once, mo_srgb_init);
   if (!mo_level_open(&from, t, 0, true))
      return;
   for (unsigned l = 1; l < t->desc.levels; l++) {
      if (!mo_level_open(&to, t, l, false))
         break;
      if (bytes)
         mo_mipmap_level(&from, &to, channels, srgb);
      else
         mm_mipmap_level_cpu(mo_texture_format(t), from.texels, from.width, from.height, from.pitch, to.texels, to.width,
                             to.height, to.pitch);
      mo_level_close(&from, from.level > 0);
      from = to;
   }
   mo_level_close(&from, from.level > 0);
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
      if (mo_order_blit(op, &(struct mo_rows){(uint8_t *)src, op->st ? sp : op->bpr, szs},
                        &(struct mo_rows){dst, op->dt ? dp : op->bpr, dzs}))
         break;
      /* z slices: a 3D texture's surface stride, a buffer's bytes per image (one slice elsewhere: depth 1) */
      for (uint64_t z = 0; z < (op->d ? op->d : 1); z++)
         for (uint64_t r = 0; r < (op->h + bh - 1) / bh; r++) /* rows of blocks */
            memmove(dst + z * dzs + r * (op->dt ? dp : op->bpr), src + z * szs + r * (op->st ? sp : op->bpr),
                    (op->w + bw - 1) / bw * bpp);
      break;
   case MMD_BLIT_MIPMAPS:
      mo_mipmaps(op->dt);
      break;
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
