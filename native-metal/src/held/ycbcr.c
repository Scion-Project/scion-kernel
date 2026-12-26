/* SPDX-License-Identifier: MIT */
/* Two-plane YCbCr textures over a surface. */
#include "device/device.h"
#include "held/held.h"

pthread_once_t mo_ycc_tables_once = PTHREAD_ONCE_INIT;
uint16_t mo_ycc_srgb_knot[513];

void
mo_ycc_tables_make(void)
{
   for (unsigned j = 0; j <= 512; j++) {
      const double c = 16.0 * j / 8192.0;
      const double l = c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
      mo_ycc_srgb_knot[j] = (uint16_t)lround(l * 8192.0);
   }
}

/* Before a pass that reads it: the planes' rows that changed since they were last converted (a luma row, or a chroma
 * row the texel row filters from), into the shadow. */
void
mo_ycc_load(NmbTexture *t)
{
   struct mo_xr *xr = t->xr;
   const struct mo_ycc *y = &xr->ycc;
   const double t0 = mo_now();
   const uint64_t w = t->desc.width, h = t->desc.height, ch = xr->alpha_rows, row = xr->row_bytes,
                  crow = xr->alpha_row_bytes, cw = mo_ycc_cw(y, w);
   pthread_mutex_lock(&xr->lock);
   mo_xr_sync(t->device, xr, h);
   uint8_t *ml = xr->mirror, *mc = xr->mirror + h * row, *dl = xr->dirty, *dc = xr->dirty + h;
   for (uint64_t r = 0; r < h; r++) {
      const uint8_t *src = xr->cpu + r * xr->pitch;
      dl[r] = !xr->mirror_valid || memcmp(ml + r * row, src, row);
      if (dl[r])
         memcpy(ml + r * row, src, row); /* converted from the copy: one consistent row, whatever another process does */
   }
   for (uint64_t r = 0; r < ch; r++) {
      const uint8_t *src = xr->alpha_cpu + r * xr->alpha_pitch;
      dc[r] = !xr->mirror_valid || memcmp(mc + r * crow, src, crow);
      if (dc[r])
         memcpy(mc + r * crow, src, crow);
   }
   unsigned rows = 0;
   uint64_t lo = h, hi = 0;
   for (uint64_t r = 0; r < h; r++) {
      bool d = dl[r];
      if (y->sy) {
         const uint64_t c0 = r / 2, c1 = (r & 1) ? (c0 + 1 < ch ? c0 + 1 : ch - 1) : (c0 ? c0 - 1 : 0);
         d = d || dc[c0] || dc[c1];
      } else
         d = d || dc[r];
      if (!d)
         continue;
      uint16_t *out = (uint16_t *)(mo_texture_cpu(t) + r * t->row_pitch);
      const uint8_t *lrow = ml + r * row;
      lo = r < lo ? r : lo;
      hi = r + 1;
      for (uint64_t x = 0; x < w; x++, out += 4) {
         unsigned cb, cr, rgb[3];
         mo_ycc_chroma(y, mc, crow, cw, ch, x, r, &cb, &cr);
         mo_ycc_texel(y, mo_ycc_code(y, lrow, x), cb, cr, rgb);
         out[0] = xr->to_half[rgb[0]];
         out[1] = xr->to_half[rgb[1]];
         out[2] = xr->to_half[rgb[2]];
         out[3] = 0x3c00; /* alpha 1 */
      }
      rows++;
   }
   mo_shadow_clean(t, lo, hi);
   xr->mirror_valid = true;
   xr->stats.loads++;
   xr->stats.rows_converted += rows;
   xr->stats.load_us += (uint64_t)((mo_now() - t0) * 1e6);
   pthread_mutex_unlock(&xr->lock);
   mo_cpu_note(MO_CPU_LOAD, t0, (uint64_t)rows * t->row_pitch, "YCbCr load", w, h, t->desc.format);
   if (mm_verbose)
      fprintf(mm_verbose_out(), MM_DRIVER ": YCbCr texture %llux%llu fmt %llu: %u rows into its shadow\n",
              (unsigned long long)w, (unsigned long long)h, (unsigned long long)t->desc.format, rows);
}

/* The rows flagged in dirty[0, n) of a plane at gpu, pitch apart, row bytes each: as few ranges as the runs of them,
 * at most cap (past that one range from the first flagged row to the last) */
static unsigned
mo_ycc_runs(const uint8_t *dirty, uint64_t n, uint64_t gpu, uint64_t pitch, uint64_t row, struct mm_range *r,
            unsigned cap)
{
   unsigned k = 0;
   uint64_t first = UINT64_MAX, last = 0;
   for (uint64_t i = 0; i < n;) {
      if (!dirty[i]) {
         i++;
         continue;
      }
      uint64_t j = i;
      while (j < n && dirty[j])
         j++;
      if (first == UINT64_MAX)
         first = i;
      last = j - 1;
      if (k < cap)
         r[k] = (struct mm_range){.gpu = gpu + i * pitch, .size = (j - 1 - i) * pitch + row, .written = true};
      k++;
      i = j;
   }
   if (k > cap) {
      r[0] = (struct mm_range){.gpu = gpu + first * pitch, .size = (last - first) * pitch + row, .written = true};
      k = 1;
   }
   return k;
}

enum { MO_YCC_RUNS = 16 };

/* After a pass that stored it: the shadow into both planes -- each row converted, and written (and its lines cleaned)
 * only where it differs from the mirror, what the planes held as this texture last read or wrote them (every row while
 * the mirror is not valid). A row another process wrote since, while this one neither read nor wrote it, is not
 * rewritten when the pass's row equals the mirror's: an order of two writers that no event or lock gives, which a
 * Metal pass does not give either. The layouts stored (mo_ycc_renders: unpacked, 8 or 10 bits) have every byte of a
 * row's codes covered. A layout no pass stores (a kernel's write of an _sRGB twin, a packed or plane-1 texture: the
 * bridge drops those) leaves the planes and forgets the mirror, so that the next read converts every row again. */
void
mo_ycc_store(NmbTexture *t)
{
   struct mo_xr *xr = t->xr;
   const struct mo_ycc *y = &xr->ycc;
   const double t0 = mo_now();
   const uint64_t w = t->desc.width, h = t->desc.height, ch = xr->alpha_rows, row = xr->row_bytes,
                  crow = xr->alpha_row_bytes, cw = mo_ycc_cw(y, w);
   const unsigned max = (1u << y->bits) - 1;
   pthread_mutex_lock(&xr->lock);
   if (xr->ycc_plane1 || !mo_ycc_renders(y, w, h)) {
      xr->mirror_valid = false;
      pthread_mutex_unlock(&xr->lock);
      return;
   }
   uint8_t *ml = xr->mirror, *mc = xr->mirror + h * row, *dl = xr->dirty, *dc = xr->dirty + h;
   const uint8_t *shadow = mo_texture_cpu(t);
   uint8_t *lout = xr->scratch, *cout = xr->scratch + row;
   const bool valid = xr->mirror_valid;
#define MO_YCC_PX(px, py) ((const uint16_t *)(shadow + (py) * t->row_pitch) + (px) * 4)
#define MO_YCC_KEEP(out, mrow, bytes, flag)                                                                            \
   do {                                                                                                                \
      flag = !valid || memcmp(mrow, out, bytes);                                                                       \
      if (flag)                                                                                                        \
         memcpy(mrow, out, bytes);                                                                                     \
   } while (0)
   if (y->out == MO_YCC_CODES) { /* 4:4:4 only: a texel's Y, Cb, Cr on its own rows */
      for (uint64_t r = 0; r < h; r++) {
         for (uint64_t x = 0; x < w; x++) {
            const uint16_t *p = MO_YCC_PX(x, r);
            unsigned c[3];
            for (unsigned k = 0; k < 3; k++) {
               const float v = mo_half_to_float(p[k]);
               c[k] = v != v ? 0 : (unsigned)floor((double)(v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v) * max + 0.5);
            }
            mo_ycc_put(y, lout, x, c[1]);          /* Y: green */
            mo_ycc_put(y, cout, 2 * x, c[2]);      /* Cb: blue */
            mo_ycc_put(y, cout, 2 * x + 1, c[0]);  /* Cr: red */
         }
         MO_YCC_KEEP(lout, ml + r * row, row, dl[r]);
         MO_YCC_KEEP(cout, mc + r * crow, crow, dc[r]);
      }
   } else {
      int64_t c[3][3], o[3];
      mo_ycc_rows(y, c, o);
      const unsigned tb = y->bits == 8 ? 6 : 4, ts = 26 - tb;
      for (uint64_t r = 0; r < h; r++) {
         for (uint64_t x = 0; x < w; x++) {
            const uint16_t *p = MO_YCC_PX(x, r);
            const int64_t g[3] = {mo_ycc_grid(mo_half_to_float(p[0])), mo_ycc_grid(mo_half_to_float(p[1])),
                                  mo_ycc_grid(mo_half_to_float(p[2]))};
            const int64_t term = (c[0][0] * g[0] + c[0][1] * g[1] + c[0][2] * g[2]) >> ts;
            mo_ycc_put(y, lout, x, mo_ycc_clamp_code(o[0] + ((term + (1 << (tb - 1))) >> tb), max));
         }
         MO_YCC_KEEP(lout, ml + r * row, row, dl[r]);
      }
      const unsigned k = y->sx + y->sy;
      for (uint64_t cy = 0; cy < ch; cy++) {
         for (uint64_t cx = 0; cx < cw; cx++) {
            int64_t sum[2] = {0, 0};
            for (unsigned j = 0; j <= y->sy; j++)
               for (unsigned i = 0; i <= y->sx; i++) {
                  const uint16_t *p = MO_YCC_PX((cx << y->sx) + i, (cy << y->sy) + j);
                  const int64_t g[3] = {mo_ycc_grid(mo_half_to_float(p[0])), mo_ycc_grid(mo_half_to_float(p[1])),
                                        mo_ycc_grid(mo_half_to_float(p[2]))};
                  for (unsigned q = 0; q < 2; q++)
                     sum[q] += (c[q + 1][0] * g[0] + c[q + 1][1] * g[1] + c[q + 1][2] * g[2]) >> ts;
               }
            for (unsigned q = 0; q < 2; q++)
               mo_ycc_put(y, cout, 2 * cx + q,
                          mo_ycc_clamp_code(o[q + 1] + ((sum[q] + ((int64_t)1 << (tb - 1 + k))) >> (tb + k)), max));
         }
         MO_YCC_KEEP(cout, mc + cy * crow, crow, dc[cy]);
      }
   }
#undef MO_YCC_KEEP
#undef MO_YCC_PX
   uint64_t written = 0;
   for (uint64_t r = 0; r < h; r++)
      if (dl[r]) {
         memcpy(xr->cpu + r * xr->pitch, ml + r * row, row);
         written++;
      }
   for (uint64_t r = 0; r < ch; r++)
      if (dc[r]) {
         memcpy(xr->alpha_cpu + r * xr->alpha_pitch, mc + r * crow, crow);
         written++;
      }
   struct mm_gpu *gpu = t->device->gpu;
   unsigned nr = 0;
   if (written) {
      struct mm_range r[2 * MO_YCC_RUNS];
      nr = mo_ycc_runs(dl, h, xr->gpu, xr->pitch, row, r, MO_YCC_RUNS);
      nr += mo_ycc_runs(dc, ch, xr->alpha_gpu, xr->alpha_pitch, crow, r + nr, MO_YCC_RUNS);
      if (xr->buffer->bo.imported && gpu->sync_by_caller && gpu->ops->sync)
         gpu->ops->sync(gpu->impl, r, nr);
   }
   xr->mirror_valid = true;
   xr->stats.stores++;
   xr->stats.rows_stored += written;
   xr->stats.store_ranges += nr;
   xr->stats.store_us += (uint64_t)((mo_now() - t0) * 1e6);
   const bool wc = !xr->shadow_buf;
   pthread_mutex_unlock(&xr->lock);
   mo_cpu_note(MO_CPU_STORE, t0, h * t->row_pitch, "YCbCr store", w, h, t->desc.format);
   if (wc)
      __atomic_fetch_add(&mo_cpu.wc_stores, 1, __ATOMIC_RELAXED);
}

/* A two-plane YCbCr texture of desc over a plane of the surface sp names (the frontend's import of its pages, b), the
 * matrix resolved (mo_ycc_matrix; -1: one Metal does not read): held in an RGBA16Float shadow (held/ycbcr.h). Plane 0
 * reads both planes. Plane 1, as the bridge reads it, of an unpacked surface whose chroma is not halved vertically
 * ('422v', '444f', '_RB4', ...): its codes are the luma, its rows plane 1's, the chroma codes zero; no pass stores it.
 * Refused by name: plane 1 of a 4:2:0 or packed surface, an OSType whose codes are not the format's (bits, packing) or
 * whose chroma plane is coarser than the format's, a matrix Metal does not read, a size other than the surface's, and
 * planes whose rows do not hold their codes, overlap or lie outside the buffer. */
NmbTexture *
mo_texture_new_ycc(NmbBuffer *b, const struct NmbTextureDescriptor *desc, const struct NmbSurfacePlane *sp, int matrix)
{
   struct mo_ycc y;
   char cc[5];
   mo_ycc_format(desc->format, &y);
   unsigned sbits = 0, ssx = 0, ssy = 0;
   bool spacked = false, video = false;
   const bool known = sp->has_ycbcr && mo_ycc_surface(sp->pixel_format, &sbits, &spacked, &video, &ssx, &ssy);
   const bool plane1 = sp->plane == 1;
   if (!known || sbits != y.bits || spacked != y.packed || (ssx && !y.sx) || (ssy && !y.sy) || sp->plane > 1 ||
       (plane1 && (spacked || ssy)) || matrix < 0) {
      MMD_REFUSE(MM_DRIVER ": not supported: a two-plane YCbCr texture (format %llu) over plane %llu of an IOSurface of "
                 "OSType '%s'%s%s%s (N13: plane 0 of a two-plane surface of the format's codes and no coarser chroma, "
                 "or plane 1 of an unpacked one whose chroma is not halved vertically; matrix BT.601, BT.709, BT.2020 "
                 "or SMPTE 240M)", (unsigned long long)desc->format, (unsigned long long)sp->plane,
                 mo_fourcc(sp->pixel_format, cc), sp->has_ycbcr ? "" : " without a second plane",
                 matrix < 0 ? ", matrix " : "", matrix < 0 ? (sp->matrix ? sp->matrix : "?") : "");
      return NULL;
   }
   y.video = video;
   y.matrix = (uint8_t)matrix;
   const uint64_t w = desc->width, h = desc->height, cw = mo_ycc_cw(&y, w), ch = mo_ycc_ch(&y, h);
   const uint64_t row = mo_ycc_row_bytes(&y, w), crow = mo_ycc_row_bytes(&y, 2 * cw);
   const uint64_t lend = sp->offset + sp->bytes_per_row * (h - 1) + row,
                  cend = sp->chroma_offset + sp->chroma_bytes_per_row * (ch - 1) + crow;
   const bool planes_ok = plane1 ? sp->offset == sp->chroma_offset && sp->bytes_per_row == sp->chroma_bytes_per_row
                                 : sp->chroma_bytes_per_row >= crow && cend <= b->length &&
                                      (sp->chroma_offset >= lend || cend <= sp->offset);
   if (!w || !h || w != sp->width || h != sp->height || desc->levels != 1 || sp->bytes_per_row < row ||
       lend > b->length || !b->bo.cpu || !planes_ok) {
      MMD_REFUSE(MM_DRIVER ": not supported: a %llux%llu two-plane YCbCr texture (format %llu) over plane %llu of a "
                 "%llux%llu IOSurface of OSType '%s', at %llu (%llu bytes a row), chroma at %llu (%llu bytes a row), in "
                 "a %llu-byte buffer (N13: the surface's size, one level, rows that hold their codes, planes apart and "
                 "inside the buffer)", (unsigned long long)w, (unsigned long long)h, (unsigned long long)desc->format,
                 (unsigned long long)sp->plane, (unsigned long long)sp->width, (unsigned long long)sp->height,
                 mo_fourcc(sp->pixel_format, cc), (unsigned long long)sp->offset,
                 (unsigned long long)sp->bytes_per_row, (unsigned long long)sp->chroma_offset,
                 (unsigned long long)sp->chroma_bytes_per_row, (unsigned long long)b->length);
      return NULL;
   }
   struct NmbTextureDescriptor held = *desc;
   held.format = 115;
   held.options &= ~0xf0ull; /* the shadow is the driver's memory */
   if (!mo_texture_desc_ok(&held, false))
      return NULL;
   pthread_once(&mo_ycc_tables_once, mo_ycc_tables_make);
   struct mo_xr *xr = calloc(1, sizeof(*xr));
   const unsigned den = mo_ycc_den(&y);
   if (xr) {
      xr->mirror = malloc(h * row + ch * crow);
      xr->dirty = malloc(h + ch);
      xr->to_half = malloc((den + 1) * sizeof(uint16_t));
      xr->scratch = malloc(row + crow);
      xr->zero = plane1 ? calloc(1, crow) : NULL;
   }
   const bool mem = xr && xr->mirror && xr->dirty && xr->to_half && xr->scratch && (!plane1 || xr->zero);
   const bool gpu_converts = mo_conv_on() && mo_conv_plane_ok(b->bo.gpu + sp->offset, sp->bytes_per_row) &&
                             (plane1 || mo_conv_plane_ok(b->bo.gpu + sp->chroma_offset, sp->chroma_bytes_per_row));
   NmbTexture *t = mem ? mo_shadow_new(b->device, &held, xr, gpu_converts) : NULL;
   if (!t) {
      if (!mem)
         MMD_REFUSE(MM_DRIVER ": out of memory");
      else
         mm_set_call("texture_new_iosurface");
      mo_xr_free(xr);
      return NULL;
   }
   for (unsigned i = 0; i <= den; i++)
      xr->to_half[i] = mo_half_from_float((float)((double)i / den));
   pthread_mutex_init(&xr->lock, NULL);
   xr->buffer = b;
   nm_ref(&b->refs);
   xr->is_ycc = true;
   xr->ycc = y;
   xr->sp = *sp;
   xr->sp.matrix = NULL;
   xr->matrix = matrix;
   xr->ycc_plane1 = plane1;
   xr->cpu = (uint8_t *)b->bo.cpu + sp->offset;
   xr->gpu = b->bo.gpu + sp->offset;
   xr->pitch = sp->bytes_per_row;
   if (plane1) {
      xr->alpha_cpu = xr->zero; /* every chroma row the one zeroed row */
      xr->alpha_gpu = 0;
      xr->alpha_pitch = 0;
   } else {
      xr->alpha_cpu = (uint8_t *)b->bo.cpu + sp->chroma_offset;
      xr->alpha_gpu = b->bo.gpu + sp->chroma_offset;
      xr->alpha_pitch = sp->chroma_bytes_per_row;
   }
   xr->alpha_rows = ch;
   xr->row_bytes = row;
   xr->alpha_row_bytes = crow;
   t->xr = xr;
   t->stale = 0; /* the shadow is converted in full before a pass reads it */
   t->desc.format = desc->format;
   return t;
}
