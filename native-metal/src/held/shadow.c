/* SPDX-License-Identifier: MIT */
/* The driver's own copy a held texture is drawn to and sampled from, and when it is loaded and stored. */
#include "held/held.h"
#include "queue/queue.h"
#include "encode/encode.h"

#include <sys/mman.h>

NmbTexture *
mo_texture_new_held(NmbDevice *d, const struct NmbTextureDescriptor *desc)
{
   if (!mo_texture_desc_ok(desc, true))
      return NULL;
   const uint64_t pitch = mo_row_pitch(desc->format, desc->width);
   const unsigned levels = desc->levels > 1 ? (unsigned)desc->levels : 1;
   const bool memoryless = ((desc->options >> 4) & 0xf) == 3;
   bool afbc = !memoryless && mo_texture_use_afbc(desc);
   /* an AFBC texture's memory fits its linear layout too, so a CPU blit before any GPU use may demote it in place */
   uint64_t size = mo_texture_bytes(d, desc);
   if (afbc) {
      const uint64_t a = mm_image_size_afbc(desc->format, (uint32_t)desc->width, (uint32_t)desc->height, levels);
      size = a > size ? a : size;
   }
   if (!size) {
      mm_set_call("texture_new");
      return NULL;
   }
   if (memoryless) {
      /* MTLStorageModeMemoryless: no memory, a target in the tile buffer only */
      return mo_texture_make(d, desc, NULL, 0, pitch, NULL, false);
   }
   struct mm_bo bo;
   bool recycled = false;
   if (!mo_bo_take(d, size, false, "mmd-texture", &bo, &recycled))
      return NULL;
   const bool zero = afbc && mo_afbc_zero_on();
   if (zero && !bo.cpu) {
      /* no CPU view to zero the headers through: linear (the memory fits it), never AFBC over old bytes */
      afbc = false;
      __atomic_add_fetch(&mo_afbc_unmapped, 1, __ATOMIC_RELAXED);
   }
   NmbTexture *t = mo_texture_make(d, desc, NULL, bo.gpu, afbc ? 0 : pitch, &bo, afbc);
   if (!t)
      mo_bo_put(d, &bo);
   else if (afbc) {
      __atomic_add_fetch(&mo_afbc_made, 1, __ATOMIC_RELAXED);
      if (zero) {
         __atomic_add_fetch(&mo_afbc_zeroed, 1, __ATOMIC_RELAXED);
         __atomic_add_fetch(&mo_afbc_zeroed_bytes, mm_image_afbc_zero_headers(t->image, bo.cpu), __ATOMIC_RELAXED);
      }
   } else
      t->stale = !recycled || !bo.cpu ? 0
                 : desc->type == 2 && desc->levels <= 16 ? (uint16_t)((1u << desc->levels) - 1) : 1;
   return t;
}

/* Bytes a pixel of an extended-range format the driver converts over a buffer; 0 for any other format. */
uint32_t
mo_xr_bytes_per_pixel(uint64_t format)
{
   switch (format) {
   case 552: case 553: return 8; /* BGRA10_XR(_sRGB) */
   case 554: case 555: return 4; /* BGR10_XR(_sRGB) */
   case 550: case 551: return 4; /* RGB10A8_2P_XR10(_sRGB): plane 0's colour word (plane 1: a byte) */
   case 576: case 577: return 2; /* R10Unorm_X6(_sRGB): a 16-bit word, the code in bits 6-15 */
   case 578: case 579: return 4; /* RG10Unorm_X12(_sRGB): two such words, red then green */
   default: return 0;
   }
}

/* The texture whose memory a texture (or a view of it) is, when that is an XR texture over a buffer */
NmbTexture *
mo_xr_root(NmbTexture *t)
{
   while (t && !t->xr && t->of)
      t = t->of;
   return t && t->xr ? t : NULL;
}

/* The packed memory's lines out of the processors' caches (cacheable pages the Mali does not snoop: another process's
 * GPU reads or wrote them), before the CPU reads it and after it wrote it. */
unsigned
mo_xr_ranges(const struct mo_xr *xr, uint64_t height, struct mm_range r[2])
{
   /* each plane's own rows: the colour plane's, and the alpha plane's of a two-plane texture -- not the bytes between */
   r[0] = (struct mm_range){.gpu = xr->gpu, .size = xr->pitch * height, .written = true};
   r[1] = (struct mm_range){.gpu = xr->alpha_gpu, .size = xr->alpha_pitch * (xr->is_ycc ? xr->alpha_rows : height),
                            .written = true};
   return xr->alpha_cpu && !xr->ycc_plane1 ? 2 : 1;
}

void
mo_xr_sync(NmbDevice *d, const struct mo_xr *xr, uint64_t height)
{
   struct mm_gpu *gpu = d->gpu;
   if (!xr->buffer->bo.imported || !gpu->sync_by_caller || !gpu->ops->sync)
      return;
   struct mm_range r[2];
   gpu->ops->sync(gpu->impl, r, mo_xr_ranges(xr, height, r));
}

unsigned mm_shadow_mutation;

/* P7: an XR or YCbCr texture's shadow. The driver's own memory (CREATE_BO) is mapped write-combined, and every store
 * reads the whole shadow back (RGBA16Float: 11 MiB for an 828x1702 surface) at about 25 MB/s -- near half a second a
 * store on the phone, on the completion thread, with every later command buffer waiting behind it. The shadow is
 * instead this process's own pages (cached), imported as a no-copy buffer: the processors read it at memory speed, and
 * the cache maintenance is the import's: a load cleans the rows it converted (mo_shadow_clean), and after a pass the
 * ranges it wrote are invalidated (mo_sync_segment) before the store reads them -- about a millisecond a side for a
 * full screen. Where an import is not possible (no IMPORT_HOST), the shadow is the driver's memory as before. */

/* G1: whether a plane at gpu, pitch bytes a row, is a linear image the conversion passes take (mo_conv_alias) */
bool
mo_conv_plane_ok(uint64_t gpu, uint64_t pitch)
{
   return gpu && gpu % 64 == 0 && pitch % 16 == 0;
}

/* gpu_converts (G1): the conversions are GPU passes, the shadow memory only the GPU touches -- the driver's own, which
 * takes no cache maintenance (a cached import would be invalidated after every pass that writes it) */
NmbTexture *
mo_shadow_new(NmbDevice *d, const struct NmbTextureDescriptor *held, struct mo_xr *xr, bool gpu_converts)
{
   if (gpu_converts || mm_shadow_mutation == 1 || !d->gpu->ops->bo_import)
      return mo_texture_new_held(d, held);
   if (!mo_texture_desc_ok(held, true))
      return NULL;
   const uint64_t pitch = mo_row_pitch(held->format, held->width);
   const uint64_t size = mo_texture_bytes(d, held);
   if (!size) {
      mm_set_call("texture_new");
      return NULL;
   }
   const uint64_t len = (size + 16383) & ~(uint64_t)16383; /* whole 16 KiB pages: the kernel's import unit */
   void *mem = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
   if (mem == MAP_FAILED)
      return mo_texture_new_held(d, held);
   NmbBuffer *b = mmd_buffer_new_no_copy(d, mem, len, 0);
   if (!b) {
      munmap(mem, len);
      return mo_texture_new_held(d, held);
   }
   pthread_mutex_lock(&d->imports_lock);
   b->shadow = true;
   b->cpu_dirty = false;
   pthread_mutex_unlock(&d->imports_lock);
   NmbTexture *t = mo_texture_make(d, held, b, b->bo.gpu, pitch, NULL, false);
   if (!t) {
      mmd_buffer_release(b);
      munmap(mem, len);
      return NULL;
   }
   xr->shadow_buf = b;
   xr->shadow_mem = mem;
   xr->shadow_len = len;
   xr->stats.shadow_cached = true;
   return t;
}

/* A load's converted rows [lo, hi) of a cached shadow, cleaned: the GPU reads memory, not the processors' caches. */
void
mo_shadow_clean(NmbTexture *t, uint64_t lo, uint64_t hi)
{
   struct mo_xr *xr = t->xr;
   struct mm_gpu *gpu = t->device->gpu;
   if (!xr->shadow_buf || lo >= hi || mm_shadow_mutation == 2 || !gpu->sync_by_caller || !gpu->ops->sync)
      return;
   const struct mm_range r = {.gpu = t->base + lo * t->row_pitch, .size = (hi - lo) * t->row_pitch, .written = true};
   gpu->ops->sync(gpu->impl, &r, 1);
   xr->stats.shadow_cleaned += r.size;
}

unsigned
mm_objects_texture_xr_ranges(struct NmbTexture *t, struct mm_range out[2])
{
   return t && t->xr ? mo_xr_ranges(t->xr, t->desc.height, out) : 0;
}

/* Before a pass that reads it: the rows of the buffer that changed since they were last converted, into the shadow. */

static void
mo_xr_load(NmbTexture *t)
{
   struct mo_xr *xr = t->xr;
   if (xr->is_ycc) {
      mo_ycc_load(t);
      return;
   }
   const double t0 = mo_now();
   const uint64_t w = t->desc.width, h = t->desc.height, row = w * xr->bpp, arow = xr->alpha_cpu ? w : 0;
   pthread_mutex_lock(&xr->lock);
   mo_xr_sync(t->device, xr, h);
   unsigned rows = 0;
   uint64_t lo = h, hi = 0;
   for (uint64_t y = 0; y < h; y++) {
      uint8_t *m = xr->mirror + y * (row + arow), *ma = arow ? m + row : NULL;
      const uint8_t *src = xr->cpu + y * xr->pitch, *asrc = arow ? xr->alpha_cpu + y * xr->alpha_pitch : NULL;
      if (xr->mirror_valid && !memcmp(m, src, row) && (!arow || !memcmp(ma, asrc, arow)))
         continue;
      memcpy(m, src, row); /* converted from the copy: one consistent row, whatever another process does meanwhile */
      if (arow)
         memcpy(ma, asrc, arow);
      mo_xr_row_to_half(xr, m, ma, (uint16_t *)(mo_texture_cpu(t) + y * t->row_pitch), w);
      rows++;
      lo = y < lo ? y : lo;
      hi = y + 1;
   }
   mo_shadow_clean(t, lo, hi);
   xr->mirror_valid = true;
   xr->stats.loads++;
   xr->stats.rows_converted += rows;
   xr->stats.load_us += (uint64_t)((mo_now() - t0) * 1e6);
   pthread_mutex_unlock(&xr->lock);
   mo_cpu_note(MO_CPU_LOAD, t0, (uint64_t)rows * t->row_pitch, "XR load", w, h, t->desc.format);
   if (mm_verbose)
      fprintf(mm_verbose_out(), MM_DRIVER ": XR texture %llux%llu fmt %llu: %u rows into its shadow\n",
              (unsigned long long)w, (unsigned long long)h, (unsigned long long)t->desc.format, rows);
}

/* After a pass that wrote it: the shadow into the buffer (and the mirror), where other processes read it. */
static void
mo_xr_store(NmbTexture *t)
{
   struct mo_xr *xr = t->xr;
   if (xr->is_ycc) {
      mo_ycc_store(t);
      return;
   }
   const double t0 = mo_now();
   const uint64_t w = t->desc.width, h = t->desc.height, row = w * xr->bpp, arow = xr->alpha_cpu ? w : 0;
   pthread_mutex_lock(&xr->lock);
   for (uint64_t y = 0; y < h; y++) {
      uint8_t *m = xr->mirror + y * (row + arow), *ma = arow ? m + row : NULL;
      mo_xr_row_from_half(xr, (const uint16_t *)(mo_texture_cpu(t) + y * t->row_pitch), m, ma, w);
      memcpy(xr->cpu + y * xr->pitch, m, row);
      if (arow)
         memcpy(xr->alpha_cpu + y * xr->alpha_pitch, ma, arow);
   }
   mo_xr_sync(t->device, xr, h);
   xr->mirror_valid = true;
   xr->stats.stores++;
   xr->stats.store_us += (uint64_t)((mo_now() - t0) * 1e6);
   const bool wc = !xr->shadow_buf;
   pthread_mutex_unlock(&xr->lock);
   mo_cpu_note(MO_CPU_STORE, t0, h * t->row_pitch, "XR store", w, h, t->desc.format);
   if (wc)
      __atomic_fetch_add(&mo_cpu.wc_stores, 1, __ATOMIC_RELAXED);
}

/* The XR textures a pass uses, at its boundaries: loads before it (after == false), stores after it. A colour
 * attachment the pass does not store leaves the shadow as the tile buffer left it, which is not the buffer: the
 * mirror is forgotten, and the next pass that reads the texture converts every row again. */
void
mo_xr_pass(const struct mmd_pass *rec, bool after)
{
   for (unsigned i = 0; i < rec->nr_xr; i++) {
      struct mo_xr *xr = rec->xr[i].t->xr;
      if (!after && rec->xr[i].load)
         mo_xr_load(rec->xr[i].t);
      if (after && rec->xr[i].store)
         mo_xr_store(rec->xr[i].t);
      else if (after && rec->xr[i].discard) {
         pthread_mutex_lock(&xr->lock);
         xr->mirror_valid = false;
         pthread_mutex_unlock(&xr->lock);
      }
   }
   /* P8: a conversion's stores out to the GPU from this thread (the completion thread's stores are read by passes the
    * submit thread sends; a mutex orders them for processors, not for the GPU) */
   if (rec->nr_xr)
      mm_write_barrier();
}

/* An encoder's note that its pass reads (load) or writes (store) a texture: kept when it is an XR texture over a
 * buffer (or a view of one), with a reference until the command buffer goes. */
bool
mo_xr_note(NmbEncoder *e, NmbTexture *t, bool load, bool store, bool discard)
{
   NmbTexture *root = mo_xr_root(t);
   if (!root || (!load && !store && !discard))
      return true;
   for (unsigned i = 0; i < e->nr_xr; i++)
      if (e->xr[i].t == root) {
         e->xr[i].load |= load;
         e->xr[i].store |= store;
         e->xr[i].discard |= discard;
         return true;
      }
   struct mmd_xr_use *n = realloc(e->xr, (e->nr_xr + 1) * sizeof(*n));
   if (!n) {
      MMD_REFUSE(MM_DRIVER ": out of memory");
      return false;
   }
   e->xr = n;
   nm_ref(&root->refs);
   e->xr[e->nr_xr++] = (struct mmd_xr_use){root, load, store, discard};
   return true;
}

void
mo_xr_uses_release(struct mmd_xr_use *xr, unsigned n)
{
   for (unsigned i = 0; i < n; i++)
      mmd_texture_release(xr[i].t);
   free(xr);
}

void
mo_xr_free(struct mo_xr *xr)
{
   if (!xr)
      return;
   pthread_mutex_destroy(&xr->lock);
   mmd_buffer_release(xr->buffer);
   mmd_buffer_release(xr->shadow_buf);
   if (xr->shadow_mem)
      munmap(xr->shadow_mem, xr->shadow_len);
   free(xr->mirror);
   free(xr->dirty);
   free(xr->to_half);
   free(xr->scratch);
   free(xr->zero);
   mo_conv_tex_free(xr->gc);
   free(xr);
}

/* Whether a pass may store into the texture (or view) t: false, refused by name, for a two-plane YCbCr texture whose
 * layout or size no store is defined for (held/ycbcr.h's mo_ycc_renders) */
bool
mo_ycc_target_ok(NmbTexture *t, unsigned i)
{
   NmbTexture *root = mo_xr_root(t);
   if (!root || !root->xr->is_ycc ||
       (!root->xr->ycc_plane1 && mo_ycc_renders(&root->xr->ycc, root->desc.width, root->desc.height)))
      return true;
   MMD_REFUSE(MM_DRIVER ": not supported: rendering into a %llux%llu two-plane YCbCr texture of format %llu%s on colour "
              "attachment %u (N13: the unpacked YCBCR8/10 formats at sizes their chroma blocks tile, and RGB8/10_444_2P; "
              "not the _sRGB twins, the packed or the subsampled code formats, nor a texture over plane 1)", (unsigned long long)root->desc.width,
              (unsigned long long)root->desc.height, (unsigned long long)root->desc.format,
              root->xr->ycc_plane1 ? " over plane 1" : "", i);
   return false;
}

bool
mm_objects_texture_xr(struct NmbTexture *t, void **shadow, uint64_t *shadow_gpu, uint64_t *shadow_pitch,
                      struct mm_xr_stats *stats)
{
   if (!t || !t->xr)
      return false;
   *shadow = mo_texture_cpu(t);
   *shadow_gpu = t->base;
   *shadow_pitch = t->row_pitch;
   pthread_mutex_lock(&t->xr->lock);
   *stats = t->xr->stats;
   pthread_mutex_unlock(&t->xr->lock);
   return true;
}
