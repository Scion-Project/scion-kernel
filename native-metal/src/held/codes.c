/* SPDX-License-Identifier: MIT */
/* Extended-range colours as they are in memory, to halves and back. */
#include "held/held.h"

uint16_t
mo_half_from_float(float f)
{
   union { float f; uint32_t u; } v = {f};
   const uint16_t sign = (uint16_t)((v.u >> 16) & 0x8000);
   const float a = fabsf(f);
   if (a != a)
      return 0x7e00;
   if (a == 0.0f)
      return sign;
   if (a >= 65520.0f)
      return sign | 0x7c00;
   if (a < 6.103515625e-05f) /* a subnormal half: a multiple of 2^-24 */
      return sign | (uint16_t)lrintf(a * 16777216.0f);
   int e;
   const float m = frexpf(a, &e); /* a = m * 2^e, m in [0.5, 1) */
   uint32_t mant = (uint32_t)lrintf((m * 2.0f - 1.0f) * 1024.0f), exp = (uint32_t)(e - 1 + 15);
   if (mant == 1024) {
      mant = 0;
      exp++;
   }
   return sign | (uint16_t)(exp << 10) | (uint16_t)mant;
}

float
mo_half_to_float(uint16_t h)
{
   const uint32_t exp = (h >> 10) & 31, mant = h & 1023;
   float v;
   if (exp == 0)
      v = ldexpf((float)mant, -24);
   else if (exp == 31)
      v = mant ? NAN : INFINITY;
   else
      v = ldexpf((float)(mant | 1024), (int)exp - 25);
   return (h & 0x8000) ? -v : v;
}

static float
mo_srgb_to_linear(float v)
{
   const float a = fabsf(v), l = a <= 0.04045f ? a / 12.92f : powf((a + 0.055f) / 1.055f, 2.4f);
   return v < 0 ? -l : l;
}

static float
mo_linear_to_srgb(float v)
{
   const float a = fabsf(v), s = a <= 0.0031308f ? a * 12.92f : 1.055f * powf(a, 1.0f / 2.4f) - 0.055f;
   return v < 0 ? -s : s;
}

struct mo_xr_code_tables mo_xr_tables;

pthread_once_t mo_xr_tables_once = PTHREAD_ONCE_INIT;

static uint16_t
mo_xr_code(float v, unsigned kind)
{
   if (v != v)
      v = 0.0f;
   if (kind == 2)
      v = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
   else if (kind == 1)
      v = mo_linear_to_srgb(v);
   const float c = v * 510.0f + 384.0f;
   return c <= 0.0f ? 0 : c >= 1023.0f ? 1023 : (uint16_t)lrintf(c);
}

void
mo_xr_tables_make(void)
{
   for (unsigned k = 0; k < 3; k++) {
      for (unsigned x = 0; x < 1024; x++) {
         float v = ((float)x - 384.0f) / 510.0f;
         if (k == 1)
            v = mo_srgb_to_linear(v);
         else if (k == 2)
            v = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
         mo_xr_tables.to_half[k][x] = mo_half_from_float(v);
      }
      for (unsigned h = 0; h < 65536; h++)
         mo_xr_tables.to_code[k][h] = mo_xr_code(mo_half_to_float((uint16_t)h), k);
   }
   for (unsigned b = 0; b < 256; b++)
      mo_xr_tables.a8_to_half[b] = mo_half_from_float((float)b / 255.0f);
   for (unsigned h = 0; h < 65536; h++) {
      float a = mo_half_to_float((uint16_t)h);
      a = a != a || a < 0.0f ? 0.0f : a > 1.0f ? 1.0f : a;
      mo_xr_tables.half_to_a8[h] = (uint8_t)lrintf(a * 255.0f);
   }
   for (unsigned k = 0; k < 2; k++) {
      for (unsigned c = 0; c < 1024; c++)
         mo_xr_tables.x6_to_half[k][c] = mo_half_from_float(k ? mo_srgb_to_linear((float)c / 1023.0f)
                                                              : (float)c / 1023.0f);
      for (unsigned h = 0; h < 65536; h++) {
         float v = mo_half_to_float((uint16_t)h);
         v = v != v || v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
         mo_xr_tables.to_x6[k][h] = (uint16_t)lrintf((k ? mo_linear_to_srgb(v) : v) * 1023.0f);
      }
   }
}

/* One row of packed XR into RGBA16Float, and back */
void
mo_xr_row_to_half(const struct mo_xr *xr, const uint8_t *in, const uint8_t *alpha, uint16_t *out, uint64_t width)
{
   const uint16_t *c = mo_xr_tables.to_half[xr->srgb], *a = mo_xr_tables.to_half[2];
   if (xr->x6) {
      const uint16_t *k = mo_xr_tables.x6_to_half[xr->srgb];
      for (uint64_t x = 0; x < width; x++, out += 4) {
         uint16_t ch[2] = {0, 0};
         memcpy(ch, in + x * xr->bpp, xr->bpp);
         out[0] = k[ch[0] >> 6];
         out[1] = xr->bpp == 4 ? k[ch[1] >> 6] : 0;
         out[2] = 0;
         out[3] = 0x3c00; /* a channel the format lacks reads 0, alpha 1 */
      }
      return;
   }
   for (uint64_t x = 0; x < width; x++, out += 4) {
      if (xr->bpp == 4) {
         uint32_t w;
         memcpy(&w, in + x * 4, 4);
         out[0] = c[(w >> 20) & 1023];
         out[1] = c[(w >> 10) & 1023];
         out[2] = c[w & 1023];
         out[3] = alpha ? mo_xr_tables.a8_to_half[alpha[x]] : 0x3c00; /* the alpha plane's byte, or 1.0 */
      } else {
         uint16_t ch[4];
         memcpy(ch, in + x * 8, 8);
         out[0] = c[ch[2] >> 6];
         out[1] = c[ch[1] >> 6];
         out[2] = c[ch[0] >> 6];
         out[3] = a[ch[3] >> 6];
      }
   }
}

void
mo_xr_row_from_half(const struct mo_xr *xr, const uint16_t *in, uint8_t *out, uint8_t *alpha, uint64_t width)
{
   const uint16_t *c = mo_xr_tables.to_code[xr->srgb], *a = mo_xr_tables.to_code[2];
   if (xr->x6) {
      const uint16_t *k = mo_xr_tables.to_x6[xr->srgb];
      for (uint64_t x = 0; x < width; x++, in += 4) {
         const uint16_t ch[2] = {(uint16_t)(k[in[0]] << 6), (uint16_t)(k[in[1]] << 6)};
         memcpy(out + x * xr->bpp, ch, xr->bpp);
      }
      return;
   }
   for (uint64_t x = 0; x < width; x++, in += 4) {
      if (xr->bpp == 4) {
         const uint32_t w = (uint32_t)c[in[2]] | (uint32_t)c[in[1]] << 10 | (uint32_t)c[in[0]] << 20;
         memcpy(out + x * 4, &w, 4);
         if (alpha)
            alpha[x] = mo_xr_tables.half_to_a8[in[3]];
      } else {
         const uint16_t ch[4] = {(uint16_t)(c[in[2]] << 6), (uint16_t)(c[in[1]] << 6), (uint16_t)(c[in[0]] << 6),
                                 (uint16_t)(a[in[3]] << 6)};
         memcpy(out + x * 8, ch, 8);
      }
   }
}
