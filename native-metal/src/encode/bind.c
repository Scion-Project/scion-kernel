/* SPDX-License-Identifier: MIT */
/* Encoders: taken, given back and ended, and the buffers, textures and samplers bound in them. */
#include "held/held.h"
#include "queue/queue.h"
#include "encode/encode.h"
#include "blit/blit.h"

void
mo_encoder_destroy(NmbEncoder *e)
{
   if (!e)
      return;
   for (unsigned s = 0; s < 2; s++) {
      uint32_t m = e->bytes_mask[s];
      while (m) {
         const unsigned i = (unsigned)__builtin_ctz(m);
         m &= m - 1;
         free(e->bytes[s][i]);
      }
   }
   mo_xr_uses_release(e->xr, e->nr_xr);
   free(e);
}

NmbEncoder *
mo_encoder_take(NmbCommandBuffer *cb)
{
   NmbEncoder *e = cb->free_enc;
   if (e) {
      cb->free_enc = NULL;
      e->cb = cb;
      return e;
   }
   e = calloc(1, sizeof(*e));
   if (e)
      e->cb = cb;
   return e;
}

void
mo_encoder_return(NmbCommandBuffer *cb, NmbEncoder *e)
{
   if (!e)
      return;
   if (!cb || cb->free_enc) {
      mo_encoder_destroy(e);
      return;
   }
   for (unsigned s = 0; s < 2; s++) {
      uint32_t m = e->bind_mask[s];
      while (m) {
         const unsigned i = (unsigned)__builtin_ctz(m);
         m &= m - 1;
         e->buffer[s][i] = NULL;
         e->bind[s][i] = (struct mm_buffer_binding){0};
      }
      e->bind_mask[s] = 0;
   }
   uint32_t vm = e->vb_mask;
   while (vm) {
      const unsigned i = (unsigned)__builtin_ctz(vm);
      vm &= vm - 1;
      e->vb[i] = 0;
      e->vb_size[i] = 0;
   }
   e->vb_mask = 0;
   for (unsigned s = 0; s < 2; s++) {
      uint32_t tm = e->tex_mask[s];
      while (tm) {
         const unsigned i = (unsigned)__builtin_ctz(tm);
         tm &= tm - 1;
         e->textures[s][i] = NULL;
      }
      e->tex_mask[s] = 0;
      uint32_t sm = e->samp_mask[s];
      while (sm) {
         const unsigned i = (unsigned)__builtin_ctz(sm);
         sm &= sm - 1;
         e->samplers[s][i] = NULL;
      }
      e->samp_mask[s] = 0;
   }
   mo_xr_uses_release(e->xr, e->nr_xr);
   e->xr = NULL;
   e->nr_xr = 0;
   e->pass = NULL;
   e->compute = false;
   e->pipeline = NULL;
   e->kernel = NULL;
   e->threadgroup_length = 0;
   memset(e->viewport, 0, sizeof(e->viewport));
   memset(e->scissor, 0, sizeof(e->scissor));
   e->cull_mode = e->winding = e->fill_mode = 0;
   e->scissor_empty = false;
   memset(&e->ds, 0, sizeof(e->ds));
   e->ds_set = false;
   e->stencil_ref[0] = e->stencil_ref[1] = 0;
   memset(e->depth_bias, 0, sizeof(e->depth_bias));
   memset(e->blend_color, 0, sizeof(e->blend_color));
   cb->free_enc = e;
}

void
mmd_encoder_discard(NmbEncoder *e)
{
   if (!e)
      return;
   if (e->pass) {
      mm_pass_destroy(e->pass);
      e->pass = NULL;
   }
   NmbCommandBuffer *cb = e->cb;
   cb->open = NULL;
   mo_encoder_return(cb, e);
}

bool
mmd_encoder_end(NmbEncoder *e)
{
   NmbCommandBuffer *cb = e->cb;
   if (!e->pass) { /* a blit encoder: its operations are already in the command buffer */
      cb->open = NULL;
      const unsigned first = e->first_blit;
      mo_encoder_return(cb, e);
      mo_blits_to_gpu(cb, first); /* P7: the ones the GPU can do, as passes */
      return true;
   }
   struct mmd_pass rec = {.pass = e->pass, .xr = e->xr, .nr_xr = e->nr_xr};
   if (!mm_pass_end(e->pass, &rec.vtc_jc, &rec.frag_jc)) {
      mmd_encoder_discard(e);
      return false;
   }
   if (mo_pass_checks_on())
      (void)mm_pass_record_jobs(e->pass, rec.vtc_jc, rec.frag_jc); /* P3: checked at the submit and after the wait */
   if (rec.nr_xr) {
      cb->open = NULL; /* G1: the conversions it needs before it, passes of their own */
      mo_conv_before(cb, &rec);
      cb->open = e;
   }
   if (cb->nr_passes == cb->cap_passes) {
      unsigned cap = cb->cap_passes ? cb->cap_passes * 2 : 4;
      struct mmd_pass *n = realloc(cb->passes, cap * sizeof(*n));
      if (!n) {
         mmd_encoder_discard(e);
         MMD_REFUSE(MM_DRIVER ": out of memory");
         return false;
      }
      cb->passes = n;
      cb->cap_passes = cap;
   }
   cb->passes[cb->nr_passes++] = rec;
   e->xr = NULL; /* the pass's now */
   e->nr_xr = 0;
   e->pass = NULL;
   cb->open = NULL;
   mo_encoder_return(cb, e);
   return true;
}

/* The binding table of a stage (0 compute, 1 vertex, 2 fragment) in this encoder: a render encoder's vertex and
 * fragment tables, a compute encoder's kernel table (slot 0); -1 for any other. */
static int
mo_stage_slot(const NmbEncoder *e, uint32_t stage)
{
   if (!e || !e->pass)
      return -1; /* a blit encoder binds nothing */
   if (e->compute)
      return stage == 0 ? 0 : -1;
   return stage == 1 || stage == 2 ? (int)stage - 1 : -1;
}

/* What a draw is given of a buffer from OFFSET on, by an argument table or by its address in an argument buffer */
struct mm_buffer_binding
mo_buffer_bound(NmbBuffer *b, uint64_t offset)
{
   if (!b)
      return (struct mm_buffer_binding){0};
   mo_buffer_to_gpu(b);
   return (struct mm_buffer_binding){
      .gpu = b->bo.gpu + offset,
      .cpu = b->bo.cpu ? (const char *)b->bo.cpu + offset : NULL,
      .size = (uint32_t)(b->length - offset > UINT32_MAX ? UINT32_MAX : b->length - offset),
   };
}

/* stage: 0 compute, 1 vertex, 2 fragment. */
bool
mmd_encoder_set_buffer(NmbEncoder *e, uint32_t stage, NmbBuffer *b, uint64_t offset, uint32_t index)
{
   const int s = mo_stage_slot(e, stage);
   if (s < 0 || index >= MM_MAX_BUFFERS) {
      MMD_REFUSE(MM_DRIVER ": not supported: buffer %u of stage %u (render encoders: vertex and fragment 0..30; "
                 "compute encoders: the kernel's 0..30)", index, stage);
      return false;
   }
   if (b && offset > b->length) {
      MMD_REFUSE(MM_DRIVER ": buffer %u's offset %llu is past its length", index, (unsigned long long)offset);
      return false;
   }
   e->buffer[s][index] = b;
   e->bind[s][index] = mo_buffer_bound(b, offset);
   if (b)
      e->bind_mask[s] |= 1u << index;
   else
      e->bind_mask[s] &= ~(1u << index);
   if (stage == 1) {
      e->vb[index] = e->bind[0][index].gpu;
      e->vb_size[index] = b ? b->length - offset : 0;
      if (b)
         e->vb_mask |= 1u << index;
   }
   return true;
}

bool
mmd_encoder_set_buffer_offset(NmbEncoder *e, uint32_t stage, uint64_t offset, uint32_t index)
{
   const int s = mo_stage_slot(e, stage);
   if (s < 0 || index >= MM_MAX_BUFFERS) {
      MMD_REFUSE(MM_DRIVER ": not supported: buffer %u of stage %u (render encoders: vertex and fragment 0..30; "
                 "compute encoders: the kernel's 0..30)", index, stage);
      return false;
   }
   NmbBuffer *b = e->buffer[s][index];
   if (!b) {
      MMD_REFUSE(MM_DRIVER ": an offset for buffer %u, which no setBuffer bound", index);
      return false;
   }
   return mmd_encoder_set_buffer(e, stage, b, offset, index);
}

/* setVertexBytes: and setFragmentBytes: (Metal: up to 4 KiB), copied now as Metal does. */
bool
mmd_encoder_set_bytes(NmbEncoder *e, uint32_t stage, const void *bytes, size_t length, uint32_t index)
{
   const int s = mo_stage_slot(e, stage);
   if (s < 0 || index >= MM_MAX_BUFFERS || length > 4096 || (length && !bytes)) {
      MMD_REFUSE(MM_DRIVER ": not supported: %zu bytes at buffer %u of stage %u (vertex and fragment, or a kernel's, "
                 "up to 4 KiB)", length, index, stage);
      return false;
   }
   const size_t need = length ? length : 1;
   void *copy = e->bytes[s][index];
   if (need > e->bytes_cap[s][index]) {
      copy = realloc(copy, need);
      if (!copy) {
         MMD_REFUSE(MM_DRIVER ": out of memory");
         return false;
      }
      e->bytes[s][index] = copy;
      e->bytes_cap[s][index] = need;
      e->bytes_mask[s] |= 1u << index;
   }
   if (length)
      memcpy(copy, bytes, length);
   e->buffer[s][index] = NULL;
   e->bind[s][index] = (struct mm_buffer_binding){.cpu = copy, .size = (uint32_t)length};
   e->bind_mask[s] |= 1u << index;
   if (stage == 1) {
      e->vb[index] = 0; /* vertex data by setVertexBytes: the pass copies it at the draw (mm_draw.vertex_bytes) */
      e->vb_size[index] = length;
      e->vb_mask |= 1u << index;
   }
   return true;
}

/* T is read, or written by a kernel, by what is encoded from here on; whichever way it is given. False: with the error
 * set, for INDEX's sake */
bool
mo_texture_bound(NmbEncoder *e, NmbTexture *t, uint32_t index)
{
   /* a multisampled texture (MM_MSAA) has no memory: its samples live in the tile buffer and leave resolved (a
    * memoryless one-sample texture is another matter: the pass merge reads it from the tile buffer, G1) */
   if (t->desc.type == 4 /* MTLTextureType2DMultisample */) {
      MO_REFUSE("encoder_set_texture", MM_DRIVER ": not supported: texture %u is a multisampled texture of format %llu, "
                "which has no memory to sample or write (MM_MSAA: its samples live in the tile buffer)", index,
                (unsigned long long)t->desc.format);
      return false;
   }
   /* an XR texture over a buffer is read (and, by a kernel that may write it, written) through its shadow */
   if (!mo_xr_note(e, t, true, e->compute && (t->desc.usage & 2 /* MTLTextureUsageShaderWrite */), false))
      return false;
   mo_texture_fresh_all(t);
   mo_texture_to_gpu(t);
   return true;
}

bool
mmd_encoder_set_texture(NmbEncoder *e, uint32_t stage, NmbTexture *t, uint32_t index)
{
   const int s = mo_stage_slot(e, stage);
   if (s < 0 || index >= MM_MAX_TEXTURES) {
      MMD_REFUSE(MM_DRIVER ": not supported: texture %u of stage %u (vertex and fragment, or kernel textures 0..%u)",
                 index, stage, MM_MAX_TEXTURES - 1);
      return false;
   }
   if (t && !mo_texture_bound(e, t, index))
      return false;
   e->textures[s][index] = t ? t->image : NULL;
   if (t)
      e->tex_mask[s] |= 1u << index;
   else
      e->tex_mask[s] &= ~(1u << index);
   return true;
}

bool
mmd_encoder_set_sampler(NmbEncoder *e, uint32_t stage, NmbSampler *s, uint32_t index)
{
   const int slot = mo_stage_slot(e, stage);
   if (slot < 0 || index >= MM_MAX_SAMPLERS) {
      MMD_REFUSE(MM_DRIVER ": not supported: sampler %u of stage %u (vertex and fragment, or kernel samplers 0..%u)",
                 index, stage, MM_MAX_SAMPLERS - 1);
      return false;
   }
   e->samplers[slot][index] = s ? s->s : NULL;
   if (s)
      e->samp_mask[slot] |= 1u << index;
   else
      e->samp_mask[slot] &= ~(1u << index);
   return true;
}

/* MTLFence: the completion thread submits a command buffer's passes one after another and waits for each before the
 * next, and a queue's command buffers in commit order (Metal's fences order encoders of one queue), so whatever an
 * encoder updates a fence after is done before any later encoder that waits on it starts. A fence is an object to hold; updating and waiting have nothing to add. */
NmbFence *
mmd_fence_new(NmbDevice *d)
{
   NmbFence *f = calloc(1, sizeof(*f));
   if (!f) {
      MMD_REFUSE(MM_DRIVER ": out of memory");
      return NULL;
   }
   f->device = d;
   return f;
}

void
mmd_fence_release(NmbFence *f)
{
   free(f);
}

bool
mmd_encoder_update_fence(NmbEncoder *e, NmbFence *f, uint64_t stages)
{
   (void)stages;
   if (!e || !f) {
      MMD_REFUSE(MM_DRIVER ": updateFence: without an encoder or a fence");
      return false;
   }
   return true;
}

bool
mmd_encoder_wait_fence(NmbEncoder *e, NmbFence *f, uint64_t stages)
{
   (void)stages;
   if (!e || !f) {
      MMD_REFUSE(MM_DRIVER ": waitForFence: without an encoder or a fence");
      return false;
   }
   return true;
}
