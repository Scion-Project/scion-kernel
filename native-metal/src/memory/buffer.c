/* SPDX-License-Identifier: MIT */
/* Buffers: memory of their own, or the caller's. */
#include "device/device.h"
#include "memory/memory.h"

NmbBuffer *
mmd_buffer_new(NmbDevice *d, uint64_t length, uint64_t options, const void *bytes)
{
   (void)options; /* every buffer is shared CPU/GPU memory on this SoC */
   if (length == 0 || length > mmd_device_max_buffer_length(d)) {
      MMD_REFUSE(MM_DRIVER ": a buffer of %llu bytes", (unsigned long long)length);
      return NULL;
   }
   NmbBuffer *b = calloc(1, sizeof(*b));
   if (!b) {
      MMD_REFUSE(MM_DRIVER ": out of memory");
      return NULL;
   }
   if (!mo_bo_take(d, length, bytes == NULL, "mmd-buffer", &b->bo, NULL)) {
      free(b);
      return NULL;
   }
   b->device = d;
   b->refs = 1;
   b->length = length;
   if (bytes)
      memcpy(b->bo.cpu, bytes, length);
   mm_write_barrier(); /* P8: the copy (or the zeroing) out to the GPU before another thread commits a pass that reads it */
   return b;
}

NmbBuffer *
mmd_buffer_new_no_copy(NmbDevice *d, void *pointer, uint64_t length, uint64_t options)
{
   (void)options;
   if (!d->gpu->ops->bo_import) {
      MMD_REFUSE(MM_DRIVER ": not supported: caller memory on this GPU backend");
      return NULL;
   }
   NmbBuffer *b = calloc(1, sizeof(*b));
   if (!b) {
      MMD_REFUSE(MM_DRIVER ": out of memory");
      return NULL;
   }
   const double t0 = mo_now();
   const bool imported = d->gpu->ops->bo_import(d->gpu->impl, pointer, length, "mmd-buffer-no-copy", &b->bo);
   mo_tls_costs.import += (mo_now() - t0) * 1e3;
   mo_tls_costs.imports++;
   if (!imported) {
      free(b);
      return NULL;
   }
   b->device = d;
   b->refs = 1;
   b->length = length;
   b->cpu_dirty = true;
   pthread_mutex_lock(&d->imports_lock);
   b->imp_next = d->imports_head;
   if (d->imports_head)
      d->imports_head->imp_prev = b;
   d->imports_head = b;
   pthread_mutex_unlock(&d->imports_lock);
   return b;
}

void
mmd_buffer_release(NmbBuffer *b)
{
   if (!b || !nm_unref(&b->refs))
      return;
   NmbDevice *d = b->device;
   if (d)
      mo_name_drop(&d->named, &d->named.buffers, &b->named, b->bo.gpu, b);
   if (b->bo.imported && d) {
      pthread_mutex_lock(&d->imports_lock);
      if (b->imp_prev)
         b->imp_prev->imp_next = b->imp_next;
      else if (d->imports_head == b)
         d->imports_head = b->imp_next;
      if (b->imp_next)
         b->imp_next->imp_prev = b->imp_prev;
      b->imp_prev = b->imp_next = NULL;
      pthread_mutex_unlock(&d->imports_lock);
   }
   mo_heap_drop(&b->heap);
   mo_bo_put(d, &b->bo);
   free(b);
}

void *
mmd_buffer_contents(const NmbBuffer *b)
{
   NmbBuffer *m = (NmbBuffer *)b;
   if (m->bo.imported) {
      pthread_mutex_lock(&m->device->imports_lock);
      __atomic_store_n(&m->cpu_exposed, true, __ATOMIC_RELEASE);
      m->cpu_dirty = true;
      pthread_mutex_unlock(&m->device->imports_lock);
   }
   return b->bo.cpu;
}

/* An encoder has it now. The caller's own memory may be written by the caller at any time, so from here on it is looked
 * after as memory the CPU has written (support/coherency.c) */
void
mo_buffer_to_gpu(NmbBuffer *b)
{
   if (!b->bo.imported || __atomic_load_n(&b->cpu_exposed, __ATOMIC_ACQUIRE))
      return;
   pthread_mutex_lock(&b->device->imports_lock);
   __atomic_store_n(&b->cpu_exposed, true, __ATOMIC_RELEASE);
   b->cpu_dirty = true;
   pthread_mutex_unlock(&b->device->imports_lock);
}

uint64_t
mmd_buffer_length(const NmbBuffer *b)
{
   return b->length;
}

/* A program asks for it to write it into memory a shader reads: from here on it is a name of the buffer (named.h) */
uint64_t
mmd_buffer_gpu_address(const NmbBuffer *b)
{
   NmbBuffer *m = (NmbBuffer *)b;
   mo_name_add(&m->device->named, &m->device->named.buffers, &m->named, m->bo.gpu, m->length, m, &m->refs);
   return m->bo.gpu;
}

/* setPurgeableState: answers the state before. The driver never purges: a volatile or empty resource keeps its memory
 * and its bytes (what Metal allows: the contents of an emptied resource are undefined, not gone), so the state is only
 * remembered. MTLPurgeableState: 1 keep current (a query), 2 non-volatile, 3 volatile, 4 empty. */
uint64_t
mo_purgeable(uint64_t *slot, uint64_t state)
{
   const uint64_t before = *slot ? *slot : 2;
   if (state < 1 || state > 4) {
      MMD_REFUSE(MM_DRIVER ": MTLPurgeableState %llu", (unsigned long long)state);
      return 0;
   }
   if (state != 1)
      *slot = state;
   return before;
}

uint64_t
mmd_buffer_set_purgeable_state(const NmbBuffer *b, uint64_t state)
{
   return b ? mo_purgeable(&((NmbBuffer *)b)->purgeable, state) : 0;
}

uint8_t *
mo_buffer_cpu(const NmbBuffer *b)
{
   return b ? b->bo.cpu : NULL;
}
