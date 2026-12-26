/* SPDX-License-Identifier: MIT */
/* Buffers, and what a resource made from a heap remembers of it. */
#ifndef NM_MEMORY_H
#define NM_MEMORY_H

#include "objects.h"
#include "support/refs.h"

struct NmbHeap;

/* What a resource made from a heap keeps: the heap, the place it asked for (placement heaps), the bytes it counts
 * in the heap, and whether it was made aliasable (its bytes then count no more). */
struct mo_heap_ref {
   struct NmbHeap *heap;
   uint64_t offset, bytes;
   bool aliasable;
};

struct NmbBuffer {
   NmbDevice *device;
   struct mm_bo bo;
   uint64_t length;
   unsigned refs; /* the frontend's, one for each texture over it and each command buffer that found it (queue/holds.h) */
   uint64_t purgeable; /* MTLPurgeableState as last set: 0 means non-volatile (never set) */
   struct mo_heap_ref heap;
   bool is_iosurface, cpu_exposed, cpu_dirty;
   bool named; /* its GPU address was asked for (named.h) */
   bool tex_synced; /* mm_tex_once_mutation (tests only): a texture of it was cleaned once */
   /* P7: an XR or YCbCr texture's shadow (mo_shadow_new): the driver's own pages, cached. Its CPU writes (a load's rows)
    * are cleaned where they are made; after a pass every range the pass wrote is invalidated, for the store to read. */
   bool shadow;
   /* N13: an IOSurface import's GPU writes (segments that wrote it) since it was imported or this process wrote it:
    * the first MO_GPU_ONLY_AFTER of them are invalidated after the wait for another process's CPU reader */
   unsigned gpu_writes;
   NmbBuffer *imp_prev, *imp_next;
};

/* -- buffer.c -- */

uint64_t mo_purgeable(uint64_t *slot, uint64_t state);
uint8_t *mo_buffer_cpu(const NmbBuffer *b);
void mo_buffer_to_gpu(NmbBuffer *b);

/* -- heap.c -- */

void mo_heap_drop(struct mo_heap_ref *r);

#endif /* NM_MEMORY_H */
