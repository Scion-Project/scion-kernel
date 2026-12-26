/* SPDX-License-Identifier: MIT */
/* Heaps: a budget that buffers and textures are made from. */
#include "texture/texture.h"

/* A heap here is a budget, not one allocation: each resource made from it is its own allocation, counted against the
 * heap's size. Metal allows it: resources of a heap that alias each other have undefined contents once another
 * alias is written, so separate memory is a valid answer, with more memory used than the heap's size suggests.
 * makeAliasable gives a resource's bytes back to the heap's count (its memory is freed with the resource). A
 * placement heap takes the offsets it is given (heapOffset answers them); an automatic heap places at the next
 * aligned byte of its count. */
struct NmbHeap {
   NmbDevice *device;
   uint64_t type, size, used, purgeable;
   unsigned refs; /* the frontend's, and one for each resource made from it */
   unsigned full; /* resources an automatic heap had no room for (logged: the first) */
};

#define MO_HEAP_ALIGN 16384ull /* a page: what every allocation of this driver is rounded to */

static uint64_t
mo_heap_round(uint64_t bytes)
{
   return (bytes + MO_HEAP_ALIGN - 1) & ~(MO_HEAP_ALIGN - 1);
}

static void
mo_heap_unref(struct NmbHeap *h)
{
   if (h && nm_unref(&h->refs))
      free(h);
}

void
mo_heap_drop(struct mo_heap_ref *r)
{
   if (!r->heap)
      return;
   if (!r->aliasable)
      r->heap->used -= r->bytes;
   mo_heap_unref(r->heap);
   r->heap = NULL;
}

bool
mmd_device_heap_buffer_size_and_align(const NmbDevice *d, uint64_t length, uint64_t options, uint64_t out[2])
{
   (void)d;
   (void)options;
   out[0] = mo_heap_round(length ? length : 1);
   out[1] = MO_HEAP_ALIGN;
   return true;
}

bool
mmd_device_heap_texture_size_and_align(const NmbDevice *d, const struct NmbTextureDescriptor *in, uint64_t out[2])
{
   struct NmbTextureDescriptor held_desc = in ? *in : (struct NmbTextureDescriptor){0};
   held_desc.format = mo_held_format(held_desc.format); /* a held format's size is RGBA16Float's (mmd_texture_new) */
   const struct NmbTextureDescriptor *desc = in ? &held_desc : NULL;
   if (!mo_texture_desc_ok(desc, true))
      return false;
   const uint64_t bytes = mo_texture_bytes((NmbDevice *)d, desc);
   if (!bytes) {
      mm_set_call("device_heap_texture_size_and_align");
      return false;
   }
   out[0] = mo_heap_round(bytes);
   out[1] = MO_HEAP_ALIGN;
   return true;
}

NmbHeap *
mmd_heap_new(NmbDevice *d, uint64_t type, uint64_t size, uint64_t options)
{
   (void)options;
   if (type > 1 || size == 0) {
      MMD_REFUSE(MM_DRIVER ": not supported: a heap of type %llu and %llu bytes (automatic 0 and placement 1)",
                 (unsigned long long)type, (unsigned long long)size);
      return NULL;
   }
   NmbHeap *h = calloc(1, sizeof(*h));
   if (!h) {
      MMD_REFUSE(MM_DRIVER ": out of memory");
      return NULL;
   }
   h->device = d;
   h->type = type;
   h->size = mo_heap_round(size);
   h->refs = 1;
   return h;
}

void
mmd_heap_release(NmbHeap *h)
{
   mo_heap_unref(h);
}

uint64_t
mmd_heap_size(const NmbHeap *h)
{
   return h->size;
}

uint64_t
mmd_heap_used_size(const NmbHeap *h)
{
   return h->used;
}

uint64_t
mmd_heap_allocated_size(const NmbHeap *h)
{
   return h->size;
}

uint64_t
mmd_heap_max_available_size(const NmbHeap *h, uint64_t alignment)
{
   (void)alignment; /* every place is page aligned, past any alignment Metal asks for */
   return h->used >= h->size ? 0 : h->size - h->used;
}

uint64_t
mmd_heap_set_purgeable_state(const NmbHeap *h, uint64_t state)
{
   NmbHeap *m = (NmbHeap *)h;
   const uint64_t before = m->purgeable ? m->purgeable : 2;
   if (state >= 2 && state <= 4)
      m->purgeable = state;
   return before;
}

/* Room for `bytes` at `offset` (UINT64_MAX: the heap places it): placement heaps take the offset they are given */
static bool
mo_heap_take(NmbHeap *h, const char *call, uint64_t bytes, uint64_t offset, struct mo_heap_ref *r)
{
   const uint64_t need = mo_heap_round(bytes);
   if (h->type == 1 && offset == UINT64_MAX) {
      MO_REFUSE(call, MM_DRIVER ": a resource of a placement heap without an offset");
      return false;
   }
   const uint64_t at = h->type == 1 ? offset : h->used;
   if (h->type == 0 && need > h->size - (h->used < h->size ? h->used : h->size)) {
      /* N11: a full automatic heap is Metal's answer, not a refusal: nil, and the caller (Core Animation) makes the
       * resource elsewhere -- what maxAvailableSizeWithAlignment: told it. The error says OutOfMemory(Heap), the
       * frontend's mark for an answer it does not log (the old path's words); the first of each heap is logged here,
       * so the phone still sees a heap fill up once. */
      if (!h->full++)
         mm_log(MM_DRIVER ": %s: an automatic heap of %llu bytes is full: %llu used, %llu asked (a nil, as Metal; "
                "later ones of this heap not logged)",
                call, (unsigned long long)h->size, (unsigned long long)h->used, (unsigned long long)need);
      mm_set_error(MM_DRIVER ": OutOfMemory(Heap): %llu bytes do not fit a heap of %llu (%llu used)",
                   (unsigned long long)need, (unsigned long long)h->size, (unsigned long long)h->used);
      return false;
   }
   if (at > h->size || need > h->size - at) {
      MO_REFUSE(call, MM_DRIVER ": %llu bytes at %llu do not fit a heap of %llu (%llu used)", (unsigned long long)need,
                (unsigned long long)at, (unsigned long long)h->size, (unsigned long long)h->used);
      return false;
   }
   h->used += need;
   nm_ref(&h->refs);
   *r = (struct mo_heap_ref){.heap = h, .offset = at, .bytes = need};
   return true;
}

NmbBuffer *
mmd_heap_new_buffer(const NmbHeap *h, uint64_t length, uint64_t options, uint64_t offset)
{
   NmbHeap *m = (NmbHeap *)h;
   struct mo_heap_ref r;
   if (!mo_heap_take(m, "heap_new_buffer", length, offset, &r))
      return NULL;
   NmbBuffer *b = mmd_buffer_new(m->device, length, options, NULL);
   if (!b) {
      mo_heap_drop(&r);
      return NULL;
   }
   b->heap = r;
   return b;
}

NmbTexture *
mmd_heap_new_texture(const NmbHeap *h, const struct NmbTextureDescriptor *desc, uint64_t offset)
{
   if (mo_ycc_elsewhere(desc, "heap_new_texture"))
      return NULL;
   NmbHeap *m = (NmbHeap *)h;
   uint64_t sa[2];
   struct mo_heap_ref r;
   if (!mmd_device_heap_texture_size_and_align(m->device, desc, sa) ||
       !mo_heap_take(m, "heap_new_texture", sa[0], offset, &r))
      return NULL;
   NmbTexture *t = mmd_texture_new(m->device, desc);
   if (!t) {
      mo_heap_drop(&r);
      return NULL;
   }
   t->heap = r;
   return t;
}

bool
mmd_buffer_make_aliasable(const NmbBuffer *b)
{
   struct mo_heap_ref *r = (struct mo_heap_ref *)&b->heap;
   if (r->heap && !r->aliasable) {
      r->aliasable = true;
      r->heap->used -= r->bytes;
   }
   return true;
}

bool
mmd_buffer_is_aliasable(const NmbBuffer *b)
{
   return b->heap.aliasable;
}

uint64_t
mmd_buffer_heap_offset(const NmbBuffer *b)
{
   return b->heap.heap ? b->heap.offset : 0;
}

bool
mmd_texture_make_aliasable(const NmbTexture *t)
{
   struct mo_heap_ref *r = (struct mo_heap_ref *)&t->heap;
   if (r->heap && !r->aliasable) {
      r->aliasable = true;
      r->heap->used -= r->bytes;
   }
   return true;
}

bool
mmd_texture_is_aliasable(const NmbTexture *t)
{
   return t->heap.aliasable;
}

uint64_t
mmd_texture_heap_offset(const NmbTexture *t)
{
   return t->heap.heap ? t->heap.offset : 0;
}
