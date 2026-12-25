/* SPDX-License-Identifier: MIT */
/* The held formats' conversions as passes of the command buffer that uses the texture. */
#include "held/held.h"
#include "queue/queue.h"
#include "encode/encode.h"

void
mo_conv_tex_free(struct mo_conv_tex *g)
{
   if (!g)
      return;
   mmd_texture_release(g->shadow);
   mmd_texture_release(g->a);
   mmd_texture_release(g->b);
   free(g);
}

static NmbTexture *
mo_conv_alias(NmbDevice *d, NmbBuffer *on, uint64_t format, uint64_t w, uint64_t h, uint64_t gpu, uint64_t pitch)
{
   const struct NmbTextureDescriptor desc = {.type = 2, .format = format, .width = w, .height = h, .depth = 1,
                                             .levels = 1, .samples = 1, .array_length = 1,
                                             .usage = 1 | 4 /* shader read, render target */};
   if (!mo_conv_plane_ok(gpu, pitch))
      return NULL;
   return mo_texture_make(d, &desc, on, gpu, pitch, NULL, false);
}

/* Made at the texture's first conversion (under its lock); NULL when the GPU cannot take its planes */
static struct mo_conv_tex *
mo_conv_tex_get(NmbTexture *t)
{
   struct mo_xr *xr = t->xr;
   if (xr->gc)
      return xr->gc->ok ? xr->gc : NULL;
   struct mo_conv_tex *g = calloc(1, sizeof(*g));
   if (!g)
      return NULL;
   xr->gc = g;
   NmbDevice *d = t->device;
   NmbBuffer *on = (NmbBuffer *)xr->buffer;
   const uint64_t w = t->desc.width, h = t->desc.height;
   g->shadow = mo_conv_alias(d, NULL, 113, w, h, t->base, t->row_pitch);
   if (!xr->is_ycc) {
      struct mm_conv_key k = {.bpp = (uint8_t)xr->bpp, .x6 = xr->x6, .srgb = xr->srgb, .alpha = xr->alpha_cpu != NULL};
      uint64_t f[2];
      k.kind = MM_CONV_XR_STORE;
      mm_conv_targets(&k, f);
      g->a = mo_conv_alias(d, on, f[0], w, h, xr->gpu, xr->pitch);
      if (k.alpha)
         g->b = mo_conv_alias(d, on, 13, w, h, xr->alpha_gpu, xr->alpha_pitch);
      g->store[0] = k;
      g->store_w[0] = (uint32_t)w, g->store_h[0] = (uint32_t)h;
      g->nr_store = 1;
      k.kind = MM_CONV_XR_LOAD;
      g->load = k;
      g->ok = g->shadow && g->a && (!k.alpha || g->b);
   } else {
      const struct mo_ycc *y = &xr->ycc;
      struct mm_conv_key k = {.kind = MM_CONV_YCC_LOAD, .bits = y->bits, .unit = y->unit, .packed = y->packed,
                              .sx = y->sx, .sy = y->sy, .out = y->out, .video = y->video, .matrix = y->matrix,
                              .plane1 = xr->ycc_plane1};
      const uint64_t cw = mo_ycc_cw(y, w), ch = xr->alpha_rows;
      g->load = k;
      g->push[0] = (uint32_t)(cw - 1);
      g->push[1] = (uint32_t)(ch - 1);
      if (y->packed) {
         g->a = mo_conv_alias(d, on, 53, (w + 2) / 3, h, xr->gpu, xr->pitch);
         g->b = mo_conv_alias(d, on, 53, (2 * cw + 2) / 3, ch, xr->alpha_gpu, xr->alpha_pitch);
      } else {
         g->a = mo_conv_alias(d, on, y->unit == 2 ? 23 : 13, w, h, xr->gpu, xr->pitch);
         if (!xr->ycc_plane1)
            g->b = mo_conv_alias(d, on, y->unit == 2 ? 63 : 33, cw, ch, xr->alpha_gpu, xr->alpha_pitch);
      }
      if (!xr->ycc_plane1 && mo_ycc_renders(y, w, h)) {
         if (!y->sx && !y->sy) {
            g->store[0] = k;
            g->store[0].kind = MM_CONV_YCC_STORE_444;
            g->store_w[0] = (uint32_t)w, g->store_h[0] = (uint32_t)h;
            g->nr_store = 1;
         } else {
            g->store[0] = g->store[1] = k;
            g->store[0].kind = MM_CONV_YCC_STORE_LUMA;
            g->store[1].kind = MM_CONV_YCC_STORE_CHROMA;
            g->store_w[0] = (uint32_t)w, g->store_h[0] = (uint32_t)h;
            g->store_w[1] = (uint32_t)cw, g->store_h[1] = (uint32_t)ch;
            g->nr_store = 2;
         }
      }
      g->ok = g->shadow && g->a && (xr->ycc_plane1 || g->b);
   }
   if (!g->ok) {
      mm_log(MM_DRIVER ": G1: a %llux%llu held texture (format %llu) keeps its conversions on the CPU: its planes "
             "(at 0x%llx, %llu bytes a row) are not linear images the GPU takes", (unsigned long long)w,
             (unsigned long long)h, (unsigned long long)t->desc.format, (unsigned long long)xr->gpu,
             (unsigned long long)xr->pitch);
      return NULL;
   }
   return g;
}

/* One conversion pass: target(s) rt[], sources a, b (the atlas at 0), w x h */
static bool
mo_conv_pass(NmbCommandBuffer *cb, NmbTexture *held, const struct mm_conv_key *key, NmbTexture *rt0, NmbTexture *rt1,
             NmbTexture *src_a, NmbTexture *src_b, uint32_t w, uint32_t h, const uint32_t push[4])
{
   NmbDevice *d = cb->queue->device;
   struct mo_conv_dev *g = mo_conv_dev_get(d);
   NmbRenderPipeline *rp = g ? mo_conv_pipeline(d, g, key) : NULL;
   if (!rp)
      return false;
   struct NmbRenderPassDescriptor *pd = calloc(1, sizeof(*pd));
   if (!pd)
      return false;
   /* every texel written: nothing loaded (MTLLoadActionDontCare), all stored */
   pd->colors[0] = (struct NmbPassAttachment){.texture = rt0, .load = 0, .store = 1};
   if (rt1)
      pd->colors[1] = (struct NmbPassAttachment){.texture = rt1, .load = 0, .store = 1};
   pd->width = w;
   pd->height = h;
   NmbEncoder *e = mmd_render_encoder_new(cb, pd);
   free(pd);
   if (!e)
      return false;
   static const float tri[12] = {-1, -1, 0, 0, 3, -1, 0, 0, -1, 3, 0, 0}; /* one triangle over the target */
   const double vp[6] = {0, 0, (double)w, (double)h, 0.0, 1.0};
   bool ok = mmd_render_set_pipeline(e, rp) && mmd_encoder_set_bytes(e, 1, tri, sizeof(tri), 30) &&
             mmd_encoder_set_texture(e, 2, g->lut, 0) && mmd_encoder_set_texture(e, 2, src_a, 1) &&
             (!src_b || mmd_encoder_set_texture(e, 2, src_b, 2)) && mmd_encoder_set_sampler(e, 2, g->smp, 0) &&
             mmd_encoder_set_sampler(e, 2, g->smp, 1) && mmd_encoder_set_sampler(e, 2, g->smp, 2) &&
             mmd_render_set_viewport(e, vp);
   if (ok) {
      memcpy(e->blend_color, push, sizeof(e->blend_color)); /* the fragment function's push words (MM_FS_FAU_WORDS) */
      ok = mmd_render_draw(e, 3 /* triangles */, 0, 3, 1, 0);
   }
   /* the held texture referenced by the pass until the command buffer goes (a use that converts nothing) */
   struct mmd_xr_use *u = ok ? malloc(sizeof(*u)) : NULL;
   if (!u) {
      mmd_encoder_discard(e);
      return false;
   }
   nm_ref(&held->refs);
   *u = (struct mmd_xr_use){.t = held};
   e->xr = u;
   e->nr_xr = 1;
   return mmd_encoder_end(e);
}

static struct mo_conv_cbt *
mo_conv_cb_entry(NmbCommandBuffer *cb, NmbTexture *t)
{
   for (unsigned i = 0; i < cb->nr_conv; i++)
      if (cb->conv[i].t == t)
         return &cb->conv[i];
   struct mo_conv_cbt *n = realloc(cb->conv, (cb->nr_conv + 1) * sizeof(*n));
   if (!n)
      return NULL;
   cb->conv = n;
   n[cb->nr_conv] = (struct mo_conv_cbt){.t = t}; /* referenced by the pass that named it, until the cb goes */
   return &n[cb->nr_conv++];
}

static void mo_conv_siblings(NmbCommandBuffer *cb, NmbTexture *t);

/* Before a pass is added (mmd_encoder_end): its held textures' conversions made passes of the command buffer -- a
 * load before it where it reads a shadow not current, a store owed where it writes one. What is left on the CPU (a
 * texture the GPU cannot take, a pass that could not be made) keeps its use's flags for mo_xr_pass. */

void
mo_conv_before(NmbCommandBuffer *cb, struct mmd_pass *rec)
{
   if (!mo_conv_on())
      return;
   for (unsigned i = 0; i < rec->nr_xr; i++) {
      struct mmd_xr_use *u = &rec->xr[i];
      NmbTexture *t = u->t;
      if (!u->load && !u->store && !u->discard)
         continue;
      pthread_mutex_lock(&t->xr->lock);
      struct mo_conv_tex *g = mo_conv_tex_get(t);
      pthread_mutex_unlock(&t->xr->lock);
      struct mo_conv_cbt *c = g ? mo_conv_cb_entry(cb, t) : NULL;
      if (!c) {
         __atomic_fetch_add(&mo_conv_n_cpu, 1, __ATOMIC_RELAXED);
         continue;
      }
      if (u->load)
         mo_conv_siblings(cb, t);
      if (u->load && (!c->current || mm_conv_mutation == 5)) {
         if (!mo_conv_pass(cb, t, &g->load, g->shadow, NULL, g->a, g->b, (uint32_t)t->desc.width,
                           (uint32_t)t->desc.height, g->push)) {
            __atomic_fetch_add(&mo_conv_n_cpu, 1, __ATOMIC_RELAXED);
            continue; /* the CPU loads it before the pass */
         }
         c->current = true;
         __atomic_fetch_add(&mo_conv_n_loads, 1, __ATOMIC_RELAXED);
         pthread_mutex_lock(&t->xr->lock);
         t->xr->stats.gpu_loads++;
         pthread_mutex_unlock(&t->xr->lock);
         if (mm_verbose)
            fprintf(mm_verbose_out(), MM_DRIVER ": G1: %llux%llu format %llu: a load pass before pass %u\n",
                    (unsigned long long)t->desc.width, (unsigned long long)t->desc.height,
                    (unsigned long long)t->desc.format, cb->nr_passes);
      }
      if (u->store) {
         c->store = true;
         c->current = true; /* the pass renders the content */
      }
      /* a target not stored: the tile writeback skipped, the shadow left as it was */
      if (mm_conv_mutation != 4)
         u->load = u->store = u->discard = false;
   }
}

/* A held texture's store passes, encoded now: true when made (or when no pass stores its layout: the planes are left
 * as they are, mo_ycc_store's rule); false leaves the store to the CPU */
static bool
mo_conv_store(NmbCommandBuffer *cb, NmbTexture *t)
{
   struct mo_xr *xr = t->xr;
   struct mo_conv_tex *g = xr->gc;
   bool ok = true;
   for (unsigned s = 0; s < g->nr_store && ok; s++) {
      const bool mrt = g->store[s].kind == MM_CONV_YCC_STORE_444 || (g->store[s].kind == MM_CONV_XR_STORE &&
                                                                      g->store[s].alpha);
      NmbTexture *rt0 = g->store[s].kind == MM_CONV_YCC_STORE_CHROMA ? g->b : g->a;
      ok = mo_conv_pass(cb, t, &g->store[s], rt0, mrt ? g->b : NULL, g->shadow, NULL, g->store_w[s], g->store_h[s],
                        g->push);
   }
   pthread_mutex_lock(&xr->lock);
   xr->mirror_valid = false; /* the planes are the GPU's now: a CPU load converts them all again */
   if (g->nr_store && ok)
      xr->stats.gpu_stores++;
   pthread_mutex_unlock(&xr->lock);
   if (!g->nr_store)
      return true;
   __atomic_fetch_add(ok ? &mo_conv_n_stores : &mo_conv_n_cpu, 1, __ATOMIC_RELAXED);
   return ok;
}

/* Whether two held textures' planes share bytes (an _sRGB twin, a view over plane 1 of the same surface) */
static bool
mo_conv_overlap(const NmbTexture *a, const NmbTexture *b)
{
   if (a->xr->buffer != b->xr->buffer || mm_conv_mutation == 6)
      return false;
   struct mm_range ra[2], rb[2];
   const unsigned na = mo_xr_ranges(a->xr, a->desc.height, ra), nb = mo_xr_ranges(b->xr, b->desc.height, rb);
   for (unsigned i = 0; i < na; i++)
      for (unsigned j = 0; j < nb; j++)
         if (ra[i].gpu < rb[j].gpu + rb[j].size && rb[j].gpu < ra[i].gpu + ra[i].size)
            return true;
   return false;
}

/* Before t's load: a store owed by another texture over the same planes is made now, so the load reads it, and every
 * shadow over those planes is current no more */
static void
mo_conv_siblings(NmbCommandBuffer *cb, NmbTexture *t)
{
   for (unsigned i = 0; i < cb->nr_conv; i++) {
      struct mo_conv_cbt *c = &cb->conv[i];
      if (c->t == t || !c->store || !mo_conv_overlap(c->t, t))
         continue;
      if (!mo_conv_store(cb, c->t))
         continue; /* left to the CPU after the last pass: t reads the planes as they were */
      c->store = false;
      for (unsigned k = 0; k < cb->nr_conv; k++)
         if (k != i && mo_conv_overlap(cb->conv[k].t, c->t))
            cb->conv[k].current = false;
   }
}

/* At the commit: each owed store, passes at the command buffer's end. A store the GPU could not make is the CPU's
 * after the last pass (mo_xr_pass), as before G1. */
bool
mo_conv_commit(NmbCommandBuffer *cb)
{
   for (unsigned i = 0; i < cb->nr_conv; i++) {
      struct mo_conv_cbt *c = &cb->conv[i];
      if (!c->store)
         continue;
      NmbTexture *t = c->t;
      c->store = false;
      if (mo_conv_store(cb, t))
         continue;
      if (!cb->nr_passes)
         return false;
      struct mmd_pass *last = &cb->passes[cb->nr_passes - 1];
      struct mmd_xr_use *n = realloc(last->xr, (last->nr_xr + 1) * sizeof(*n));
      if (!n) {
         MMD_REFUSE(MM_DRIVER ": out of memory");
         return false;
      }
      nm_ref(&t->refs);
      n[last->nr_xr++] = (struct mmd_xr_use){.t = t, .store = true};
      last->xr = n;
   }
   return true;
}

static void
mo_conv_view(const NmbTexture *t, struct mm_conv_view *v)
{
   *v = t ? (struct mm_conv_view){t->base, t->row_pitch, t->desc.width, t->desc.height, t->desc.format}
          : (struct mm_conv_view){0};
}

bool
mm_objects_texture_conv(struct NmbTexture *t, struct mm_conv_info *out)
{
   memset(out, 0, sizeof(*out));
   if (!t || !t->xr)
      return false;
   pthread_mutex_lock(&t->xr->lock);
   struct mo_conv_tex *g = mo_conv_tex_get(t);
   pthread_mutex_unlock(&t->xr->lock);
   if (!g)
      return false;
   memcpy(out->load, &g->load, sizeof(g->load));
   for (unsigned i = 0; i < 2; i++)
      memcpy(out->store[i], &g->store[i], sizeof(g->store[i]));
   out->nr_store = g->nr_store;
   memcpy(out->push, g->push, sizeof(out->push));
   memcpy(out->store_w, g->store_w, sizeof(out->store_w));
   memcpy(out->store_h, g->store_h, sizeof(out->store_h));
   mo_conv_view(g->shadow, &out->shadow);
   mo_conv_view(g->a, &out->a);
   mo_conv_view(g->b, &out->b);
   return true;
}
