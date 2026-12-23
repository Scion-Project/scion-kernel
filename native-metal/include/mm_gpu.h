/* SPDX-License-Identifier: MIT */
/*
 * The GPU's memory and its submissions: what a back end gives to be driven (struct mm_gpu_ops), the memory a pass uses,
 * and the caller's own memory kept coherent with a GPU that does not look into the processors' caches.
 */
#ifndef MM_GPU_H
#define MM_GPU_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A buffer object: CPU mapping and GPU address. */
struct mm_bo {
   void *cpu;
   uint64_t gpu;
   uint64_t size;
   bool exec;
   bool imported; /* memory the caller owns (newBufferWithBytesNoCopy:, an IOSurface's pages) */
   const char *name;
};

/* A range of GPU memory a pass uses: read (a texture, a vertex or constant buffer, a loaded target) or written (a
 * stored target, a buffer a shader writes). */
struct mm_range {
   uint64_t gpu, size;
   bool written;
   /* P8: what the largest single use merged into it was (MM_USE_*, its slot) and its bytes, for "sync why" */
   uint8_t kind, slot;
   uint64_t big;
};
enum { MM_USE_TARGET, MM_USE_TEXTURE, MM_USE_INDEX, MM_USE_VERTEX, MM_USE_VS_CONSTANT, MM_USE_FS_CONSTANT,
       MM_USE_VS_DEVICE, MM_USE_FS_DEVICE, MM_USE_COMPUTE, MM_USE_KINDS };
extern const char *const mm_use_kind_names[MM_USE_KINDS];
void mm_range_take_why(struct mm_range *into, const struct mm_range *from);

/* The GPU underneath: on the host, the fake GPU (src/fake_gpu.c); on the phone (M1), starbite-drm's panfrost
 * requests (DRM_PANFROST_CREATE_BO / MMAP_BO / SUBMIT / WAIT_BO). */
struct mm_gpu_ops {
   bool (*bo_new)(void *impl, uint64_t size, bool exec, const char *name, struct mm_bo *out);
   /* Maps caller-owned, page-aligned memory for the GPU (the IOSurface path); NULL where the backend cannot. */
   bool (*bo_import)(void *impl, void *cpu, uint64_t size, const char *name, struct mm_bo *out);
   void (*bo_free)(void *impl, struct mm_bo *bo);
   /* One submission: the vertex/tiler chain (0: none), then the fragment chain (0: none). seqno: for wait. */
   bool (*submit)(void *impl, uint64_t vtc_jc, uint64_t frag_jc, uint64_t *seqno);
   /* 0 done, 1 timed out, -1 failed (fault). */
   int (*wait)(void *impl, uint64_t seqno, uint64_t timeout_ns);
   /* The caller's own memory (bo_import) kept coherent by hand, the Mali not snooping the processors' caches: the
    * imported lines of these GPU ranges cleaned and invalidated (DC CIVAC) -- before a submission, the ranges it uses;
    * after its wait, the ones it wrote. ranges NULL: every imported buffer. NULL where the backend needs none. */
   void (*sync)(void *impl, const struct mm_range *ranges, unsigned n);
   /* This imported memory is the IOSurface with that ID. NULL where the GPU's jobs all come one after the other, so that
    * nobody sees a surface half drawn. */
   void (*bo_surface)(void *impl, const struct mm_bo *bo, uint32_t surface);
};

struct mm_gpu {
   const struct mm_gpu_ops *ops;
   void *impl;
   bool simulated; /* a host test's GPU: nothing runs, so nothing is timed, reported or given back */
   /* true: the caller syncs imported memory per submission (ops->sync with the pass's ranges, mm_pass_uses); false:
    * submit and wait sync every imported buffer themselves (the probe, M1's way) */
   bool sync_by_caller;
   uint64_t gpu_id;
   uint32_t tiler_features;
   /* For a kernel's threadgroup memory (workgroup local storage), as Mesa's pan_kmod_dev_props has them: the shader
    * cores present and the thread limits. 0: the kernel did not say (src/encoder.c then assumes the most a Bifrost v6
    * part has, which can only over-allocate). */
   uint64_t shader_present;
   uint32_t max_threads_per_core, max_threads_per_wg, max_tasks_per_core;
};
/* What the backend did (mmtest --verbose, the host tests). host_sync_bytes: imported (cached, caller-owned) memory whose
 * processor cache lines were cleaned and invalidated (DC CIVAC) around the GPU's use of it: the Mali does not snoop the
 * processors' caches, so a no-copy buffer or texture the GPU writes is read back from memory only after this. */
struct mm_gpu_stats {
   uint64_t submits, waits, host_syncs, host_sync_bytes;
   /* N10.2: imported bytes a sync or an import found not mapped readable (their owner unmapped them), not touched */
   uint64_t host_sync_unmapped;
   int last_submit_vtc, last_submit_frag; /* the ioctls' return values (0, or -1 with errno) */
   int last_submit_errno, last_wait, last_wait_errno;
   uint64_t last_wait_us;
   uint64_t creates, closes, imports, import_hits;
   uint64_t creates_kind[8]; /* P8: creates by kind (MM_BO_KIND_*) */
   /* P3: the live buffers now, by what they are for (MM_BO_KIND_*): count and bytes */
   uint64_t live_bos[8], live_bytes[8];
};
enum { MM_BO_KIND_PASS, MM_BO_KIND_STATE, MM_BO_KIND_CODE, MM_BO_KIND_TEXTURE, MM_BO_KIND_BUFFER, MM_BO_KIND_HEAP,
       MM_BO_KIND_IMPORT, MM_BO_KIND_OTHER, MM_BO_KINDS };
/* P3: a buffer's kind by its name ("mm-pass", "mmd-texture", ...); imports are MM_BO_KIND_IMPORT */
unsigned mm_bo_kind(const char *name);
extern const char *const mm_bo_kind_names[MM_BO_KINDS];
void mm_gpu_get_stats(struct mm_gpu *, struct mm_gpu_stats *);
/* The GPU a device is opened over: loader is nmb_device_open's (NULL: the phone's own). NULL, with the error set, where
 * there is none. */
struct mm_gpu *mm_gpu_open(const char *loader);
void mm_gpu_close(struct mm_gpu *);
/* Cleans and invalidates the processors' cache lines of [cpu, cpu + size) to the point of coherency (aarch64: DC CIVAC
 * from EL0, which the S9's kernel traps and does; elsewhere nothing). */
void mm_cache_clean_invalidate(const void *cpu, uint64_t size);
/* DSB SY on this processor: the encoder's writes out to the GPU before a pass leaves it (MM_NO_PASS_DSB=1: none) */
void mm_pass_barrier(void);
/* P8: a DSB SY after GPU-read memory is written off the encoding thread (code, texture descriptors, pipeline state,
 * XR conversions, uploads); counted in mm_write_barriers. mm_write_barrier_mutation 1: none. */
void mm_write_barrier(void);
extern unsigned mm_write_barrier_mutation;
extern uint64_t mm_write_barriers;
/* N10.2: the same over the parts of [cpu, cpu + size) mapped readable in this process now (Darwin: vm_region; Linux:
 * /proc/self/maps); the rest is not touched. Returns the bytes cleaned, *skipped (when not NULL) the bytes left. */
uint64_t mm_cache_clean_invalidate_mapped(const void *cpu, uint64_t size, uint64_t *skipped);
/* How many bytes from cpu, up to size, are mapped readable without a gap. */
uint64_t mm_readable_bytes(const void *cpu, uint64_t size);
/* A fingerprint of the readable VM mappings backing [cpu, cpu + size), 0 if any gap/unreadable page. Used to
 * invalidate cached imports if the owner unmaps or remaps at the same virtual address. */
uint64_t mm_mapping_tag(const void *cpu, uint64_t size);
/* N13: the tag of [cpu, cpu + size) over region records (a test's, or the walk's): runs of one object at consecutive
 * offsets and one protection (prot: 1 read, 2 write, 4 execute, 8 shared) -- not the regions' bounds nor counts */
struct mm_map_rec {
   uint64_t lo, hi, object, offset;
   uint32_t prot;
   uint64_t refs; /* the object's reference count and share mode (Darwin's TOP_INFO): carried, never hashed */
   uint32_t share;
};
uint64_t mm_mapping_tag_of(const struct mm_map_rec *recs, unsigned n, const void *cpu, uint64_t size);
/* The host tests' stand-in for DC CIVAC (which faults on memory the process may not read): when set, called instead. */
extern void (*mm_cache_clean_hook)(const void *cpu, uint64_t size);

#ifdef __cplusplus
}
#endif
#endif /* MM_GPU_H */
