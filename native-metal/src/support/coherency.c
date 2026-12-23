/* SPDX-License-Identifier: MIT */
/* Memory the GPU reads and the processors write, or the other way round, where the GPU does not look into the
 * processors' caches: lines cleaned, barriers, and what of a caller's memory is mapped at all. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#endif

#include "mm_gpu.h"

void (*mm_cache_clean_hook)(const void *cpu, uint64_t size);

void
mm_cache_clean_invalidate(const void *cpu, uint64_t size)
{
   if (mm_cache_clean_hook) {
      mm_cache_clean_hook(cpu, size);
      return;
   }
#if defined(__aarch64__)
   /* From EL0. On iOS 27 it is not trapped: N1e measured 128 KiB in 13 us, about 10 GB/s (iOS 16.5's kernel trapped it,
    * about 0.67 us a 64-byte line, docs/metal.md). What keeps it cheap is syncing only a pass's ranges (mm_pass_uses). */
   uintptr_t a = (uintptr_t)cpu & ~(uintptr_t)63;
   const uintptr_t end = (uintptr_t)cpu + size;
   for (; a < end; a += 64)
      __asm__ volatile("dc civac, %0" ::"r"(a) : "memory");
   __asm__ volatile("dsb sy" ::: "memory");
#else
   (void)cpu;
   (void)size;
#endif
}

/*
 * GPU fault hunt (10 December, faults A-D on both phones): the pass's job descriptors are written through a
 * write-combined (Normal non-cacheable) mapping, and the pass goes to the GPU from another thread (the queue's submit
 * thread) after a mutex: that orders the writes for the other processors (DMB ISH), not for the GPU, which is outside
 * the inner shareable domain; the kernel's barriers run on the submitting processor, not on this one. A DSB SY here,
 * on the processor that wrote them, has every write out of its write buffers before the pass leaves it: at a pass's
 * end and at the commit. MM_NO_PASS_DSB=1 leaves it out (A/B runs: mmtest stress).
 */
void
mm_pass_barrier(void)
{
#if defined(__aarch64__)
   static int off = -1;
   int v = __atomic_load_n(&off, __ATOMIC_RELAXED);
   if (v < 0) {
      const char *e = getenv("MM_NO_PASS_DSB");
      v = e && e[0] && e[0] != '0';
      __atomic_store_n(&off, v, __ATOMIC_RELAXED);
   }
   if (!v)
      __asm__ volatile("dsb sy" ::: "memory");
#endif
}

unsigned mm_write_barrier_mutation;
uint64_t mm_write_barriers;

/* P8: the same after memory the GPU reads was written off the encoding thread: code, texture descriptors, pipeline
 * state (the pipeline threads), XR conversions (the completion thread), buffer and texture uploads (any thread). */
void
mm_write_barrier(void)
{
   if (mm_write_barrier_mutation)
      return;
   __atomic_fetch_add(&mm_write_barriers, 1, __ATOMIC_RELAXED);
   mm_pass_barrier();
}

/* N10.2: the mapping at A, up to END: *next is where the next look starts (the mapping's end, or the next mapping's
 * start when A is in a hole); the bytes from A the processors may read there, 0 in a hole or an unreadable mapping.
 * backboardd took SIGSEGV in DC CIVAC over an imported buffer of 1.13 MiB whose owner had unmapped it (80 KiB of
 * something else was mapped at its address by then): a length is never trusted beyond what is mapped. */
static uint64_t
mm_readable_run(uintptr_t a, uintptr_t end, uintptr_t *next)
{
#if defined(__APPLE__)
   vm_address_t r = (vm_address_t)a;
   vm_size_t rs = 0;
   vm_region_basic_info_data_64_t info;
   mach_msg_type_number_t cnt = VM_REGION_BASIC_INFO_COUNT_64;
   mach_port_t obj = MACH_PORT_NULL;
   if (vm_region_64(mach_task_self(), &r, &rs, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&info, &cnt, &obj) !=
       KERN_SUCCESS) {
      *next = end; /* nothing mapped at or after a */
      return 0;
   }
   if (obj != MACH_PORT_NULL)
      mach_port_deallocate(mach_task_self(), obj);
   if ((uintptr_t)r > a) {
      *next = (uintptr_t)r < end ? (uintptr_t)r : end;
      return 0;
   }
   const uintptr_t re = (uintptr_t)r + rs;
   *next = re > a && re < end ? re : end;
   return (info.protection & VM_PROT_READ) ? *next - a : 0;
#elif defined(__linux__)
   FILE *m = fopen("/proc/self/maps", "r");
   char line[512];
   *next = end;
   if (!m)
      return end - a; /* no way to tell: as before */
   uint64_t run = 0;
   while (fgets(line, sizeof(line), m)) {
      unsigned long lo, hi;
      char perms[8];
      if (sscanf(line, "%lx-%lx %7s", &lo, &hi, perms) != 3 || hi <= a)
         continue;
      if (lo > a) {
         *next = lo < end ? lo : end;
         break;
      }
      *next = hi < end ? hi : end;
      run = perms[0] == 'r' ? *next - a : 0;
      break;
   }
   fclose(m);
   return run;
#else
   *next = end;
   return end - a;
#endif
}

uint64_t
mm_readable_bytes(const void *cpu, uint64_t size)
{
   const uintptr_t a = (uintptr_t)cpu;
   const uintptr_t end = size > UINTPTR_MAX - a ? UINTPTR_MAX : a + size;
   uint64_t total = 0;
   for (uintptr_t at = a; at < end;) {
      uintptr_t next = end;
      const uint64_t run = mm_readable_run(at, end, &next);
      if (!run)
         break;
      total += run;
      at += run;
   }
   return total;
}

static uint64_t
mm_fnv1a(uint64_t h, const void *data, size_t len)
{
   const uint8_t *p = data;
   for (size_t i = 0; i < len; i++) {
      h ^= p[i];
      h *= 1099511628211ull;
   }
   return h;
}

/* N13: the identity of the memory under [a, end) as the regions that map it say, for the import cache (drm_bo_import):
 * runs of one VM object at consecutive offsets and one protection, each hashed as (object, offset at the run's start,
 * protection, length). Not the regions' bounds (a neighbour's mprotect splits a region without changing a page under
 * it), and not the object's reference or share counts: another process mapping the surface, or this one taking another
 * view of it, changes those every frame and made the cache miss (PR 531's key). Another object, another offset into it
 * (a remap), another protection or a hole changes the tag; a hole or an unreadable run gives 0, never a hit. */
struct mm_tag_acc {
   uint64_t h, at, end;
   uint64_t object, next, prot, start, len;
   bool run, bad;
};

static void
mm_tag_flush(struct mm_tag_acc *t)
{
   if (!t->run)
      return;
   const uint64_t rec[4] = {t->object, t->start, t->prot, t->len};
   t->h = mm_fnv1a(t->h, rec, sizeof(rec));
   t->run = false;
}

static void
mm_tag_add(struct mm_tag_acc *t, const struct mm_map_rec *r)
{
   if (t->bad || t->at >= t->end || r->hi <= t->at)
      return;
   if (r->lo > t->at || !(r->prot & 1 /* readable */)) {
      t->bad = true;
      return;
   }
   const uint64_t e = r->hi < t->end ? r->hi : t->end;
   const uint64_t off = r->offset + (t->at - r->lo);
   if (t->run && t->object == r->object && t->next == off && t->prot == r->prot) {
      t->len += e - t->at;
      t->next += e - t->at;
   } else {
      mm_tag_flush(t);
      *t = (struct mm_tag_acc){.h = t->h, .at = t->at, .end = t->end, .object = r->object, .next = off + (e - t->at),
                               .prot = r->prot, .start = off, .len = e - t->at, .run = true};
   }
   t->at = e;
}

static uint64_t
mm_tag_finish(struct mm_tag_acc *t)
{
   if (t->bad || t->at < t->end)
      return 0;
   mm_tag_flush(t);
   return t->h ? t->h : 1;
}

uint64_t
mm_mapping_tag_of(const struct mm_map_rec *recs, unsigned n, const void *cpu, uint64_t size)
{
   if (!cpu || !size)
      return 0;
   const uintptr_t a = (uintptr_t)cpu;
   struct mm_tag_acc t = {.h = 14695981039346656037ull, .at = a,
                          .end = size > UINTPTR_MAX - a ? UINTPTR_MAX : a + size};
   for (unsigned i = 0; i < n; i++)
      mm_tag_add(&t, &recs[i]);
   return mm_tag_finish(&t);
}

uint64_t
mm_mapping_tag(const void *cpu, uint64_t size)
{
   if (!cpu || !size)
      return 0;
   const uintptr_t a = (uintptr_t)cpu;
   struct mm_tag_acc t = {.h = 14695981039346656037ull, .at = a,
                          .end = size > UINTPTR_MAX - a ? UINTPTR_MAX : a + size};
#if defined(__APPLE__)
   while (t.at < t.end && !t.bad) {
      vm_address_t r = (vm_address_t)t.at;
      vm_size_t rs = 0;
      vm_region_basic_info_data_64_t basic;
      mach_msg_type_number_t cnt = VM_REGION_BASIC_INFO_COUNT_64;
      mach_port_t obj = MACH_PORT_NULL;
      if (vm_region_64(mach_task_self(), &r, &rs, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&basic, &cnt, &obj) !=
          KERN_SUCCESS)
         return 0;
      if (obj != MACH_PORT_NULL)
         mach_port_deallocate(mach_task_self(), obj);
      if (!rs)
         return 0;
      vm_address_t er = r;
      vm_size_t ers = 0;
      vm_region_top_info_data_t top = {0};
      mach_msg_type_number_t ecnt = VM_REGION_TOP_INFO_COUNT;
      mach_port_t eobj = MACH_PORT_NULL;
      if (vm_region_64(mach_task_self(), &er, &ers, VM_REGION_TOP_INFO, (vm_region_info_t)&top, &ecnt, &eobj) !=
          KERN_SUCCESS || er != r)
         return 0;
      if (eobj != MACH_PORT_NULL)
         mach_port_deallocate(mach_task_self(), eobj);
      const struct mm_map_rec rec = {.lo = (uint64_t)r, .hi = (uint64_t)r + rs, .object = (uint64_t)top.obj_id,
                                     .offset = (uint64_t)basic.offset, .refs = (uint64_t)top.ref_count,
                                     .share = (uint32_t)top.share_mode,
                                     .prot = (uint32_t)(((basic.protection & VM_PROT_READ) ? 1u : 0u) |
                                                        ((basic.protection & VM_PROT_WRITE) ? 2u : 0u) |
                                                        ((basic.protection & VM_PROT_EXECUTE) ? 4u : 0u))};
      const uint64_t before = t.at;
      mm_tag_add(&t, &rec);
      if (t.at == before)
         return 0;
   }
#elif defined(__linux__)
   FILE *m = fopen("/proc/self/maps", "r");
   if (!m)
      return 1;
   char line[512];
   while (t.at < t.end && !t.bad && fgets(line, sizeof(line), m)) {
      unsigned long lo = 0, hi = 0, off = 0, ino = 0;
      char perms[8] = "", dev[32] = "";
      if (sscanf(line, "%lx-%lx %7s %lx %31s %lu", &lo, &hi, perms, &off, dev, &ino) < 5 || hi <= t.at)
         continue;
      /* the object: a file's device and inode; anonymous memory 0 (its offset is its address) */
      const uint64_t object = ino ? mm_fnv1a(mm_fnv1a(14695981039346656037ull, dev, strlen(dev)), &ino, sizeof(ino))
                                  : 0;
      const struct mm_map_rec rec = {.lo = lo, .hi = hi, .object = object, .offset = off,
                                     .prot = (uint32_t)((perms[0] == 'r' ? 1u : 0u) | (perms[1] == 'w' ? 2u : 0u) |
                                                        (perms[2] == 'x' ? 4u : 0u) | (perms[3] == 's' ? 8u : 0u))};
      mm_tag_add(&t, &rec);
   }
   fclose(m);
#endif
   return mm_tag_finish(&t);
}

uint64_t
mm_cache_clean_invalidate_mapped(const void *cpu, uint64_t size, uint64_t *skipped)
{
   const uintptr_t a = (uintptr_t)cpu;
   const uintptr_t end = size > UINTPTR_MAX - a ? UINTPTR_MAX : a + size;
   uint64_t done = 0;
   for (uintptr_t at = a; at < end;) {
      uintptr_t next = end;
      const uint64_t run = mm_readable_run(at, end, &next);
      if (run)
         mm_cache_clean_invalidate((const void *)at, run);
      done += run;
      if (next <= at)
         break;
      at = next;
   }
   if (skipped)
      *skipped = (uint64_t)(end - a) - done;
   return done;
}
