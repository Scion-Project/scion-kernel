/* SPDX-License-Identifier: MIT */
/*
 * The back end's device: what lives as long as it does (the heap the GPU's tiler writes, the pools of descriptors and
 * code, the buffers of finished passes kept for the next ones, the compiled shaders on disk) and what it counts.
 */
#ifndef MM_DEVICE_H
#define MM_DEVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mm_gpu.h"

#ifdef __cplusplus
extern "C" {
#endif

struct mm_device;      /* device-wide: tiler heap, sample positions, descriptor arena, shader arena */
struct mm_shader;      /* one compiled Bifrost program and its packed state */
struct mm_pipeline;    /* a render pipeline: VS + FS, colour formats, blend, vertex layout, linked varyings */
struct mm_image;       /* a texture or render target, or a view of one: linear 2D, one or more levels */
struct mm_sampler;     /* a packed SAMPLER */
struct mm_pass;        /* one render pass being encoded */

/* MM_LAZY_HEAP=1 (an mtl2-env line; off by default): the tiler heap (MM_TILER_HEAP_MB, 16) and the sample positions
 * are made by a device's first render pass instead of at its open, so a device that never draws holds neither. */
struct mm_heap_stats {
   uint64_t bytes;           /* the tiler heap now (0: not made) */
   uint64_t positions_bytes; /* the sample positions now */
   unsigned makes;           /* times the pair was made (1 once a pass began) */
   bool lazy;                /* MM_LAZY_HEAP as the device read it at its open */
   unsigned users;           /* render passes alive that name the heap */
   unsigned releases;        /* times the heap was given back (MM_IDLE_HEAP=1, or mm_device_heap_release) */
   bool release_wanted;      /* a give-back waits for the passes alive to end */
   uint64_t high_water;      /* the most of the heap any completed pass's tiler wrote, in bytes */
   uint64_t last_used;       /* and the last completed pass's */
   uint64_t measured;        /* completed render passes whose heap descriptor was read */
};
void mm_device_heap_stats(struct mm_device *, struct mm_heap_stats *);
bool mm_device_heap_ensure(struct mm_device *);
/* The tests' twins: 1 makes the heap at device open whatever MM_LAZY_HEAP says; 2 makes one at every render pass */
extern unsigned mm_lazy_heap_mutation;
/* The heap given back: now when no render pass is alive (the bytes freed), else when the last one ends unless a pass
 * begins first (0). The next render pass makes a heap again. The driver calls it with MM_IDLE_HEAP=1 (off by default) at
 * deep idle, at memory pressure and when the process enters the background (mm_objects_background). */
uint64_t mm_device_heap_release(struct mm_device *);
/* The tests' twins: 1 gives the heap back under a pass that is alive; 2 forgets a give-back that had to wait */
extern unsigned mm_idle_heap_mutation;
/* "mali-metal: tiler heap: high-water N KiB of 16 MiB (...)": said with the driver's 10 s memory line. False before a
 * completed render pass was read. The tests' twin: 1 keeps the last pass's use as the high-water mark. */
bool mm_device_heap_line(struct mm_device *, char *out, size_t size);
extern unsigned mm_heap_mark_mutation;

struct mm_device *mm_device_new(struct mm_gpu *gpu);
void mm_device_destroy(struct mm_device *);
struct mm_gpu *mm_device_gpu(struct mm_device *);
/* Where compiled shaders are kept: DIR/mali-metal (nmb_device_open's cache directory); NULL or "": nowhere. */
void mm_device_set_cache(struct mm_device *, const char *dir);
/* What the shader cache did since the device opened (the tests). */
void mm_device_shader_stats(const struct mm_device *, unsigned *compiles, unsigned *hits, unsigned *stores);
struct mm_bo_cache_stats {
   uint64_t creates; /* kernel buffers made for passes */
   uint64_t reuses;  /* buffers a pass took from the cache instead */
   uint64_t trims;   /* buffers given back to the kernel over the limit */
   uint64_t bytes;   /* in the cache now */
   unsigned count;
};
void mm_device_bo_cache_stats(struct mm_device *, struct mm_bo_cache_stats *);
void mm_device_bo_cache_limit(struct mm_device *, uint64_t bytes); /* 0: keep nothing (default 32 MiB) */
/* The device's own pools (kernel buffers, bytes): the state pool (pipelines, samplers, textures' descriptors) and code */
void mm_device_pool_stats(struct mm_device *, unsigned *state_bos, uint64_t *state_bytes, unsigned *code_bos,
                          uint64_t *code_bytes);
/* P5: what encoding draws and dispatches cost the CPU, by the bytes it moves: a pass's (mm_pass_draw_stats) and the
 * device's since it opened, every ended pass's added (mm_device_draw_stats; the perf line's "encode" line). */
struct mm_draw_stats {
   uint64_t passes, draws;
   uint64_t pass_bytes;        /* descriptors and copies written to pass memory */
   uint64_t ubo_copies;        /* constant buffers copied into the pass (setBytes:, offsets off 16 bytes) */
   uint64_t ubo_copy_bytes;    /* their bytes */
   uint64_t buffer_read_bytes; /* of those, read out of a GPU buffer's mapping (write-combined on the phone) */
   uint64_t ubo_unbounded;     /* copies of a buffer with no air.buffer_size: the rest of the buffer, up to 64 KiB */
   uint64_t index_read_bytes;  /* indices read on the CPU for an indexed draw's vertex range */
   uint64_t pass_zeroed;       /* P6: pass memory zeroed (a recycled buffer's, as far as it is handed out) */
};
void mm_device_draw_stats(struct mm_device *, struct mm_draw_stats *);
/* P3: the pass cache's refusals: a buffer a live pass owned handed out again, a buffer put in twice */
void mm_device_bo_cache_refusals(struct mm_device *, uint64_t *double_owned, uint64_t *double_put);
/* P3: every cached pass buffer given back to the kernel; the bytes (and *count, when not NULL) */
uint64_t mm_device_bo_cache_trim(struct mm_device *, unsigned *count);
/* P8: the oldest go back until at most `keep` bytes stay */
uint64_t mm_device_bo_cache_trim_to(struct mm_device *, uint64_t keep, unsigned *count);
/* P3: destroyed images' texture payloads waiting for the next image of their size, and how many were reused */
void mm_device_payload_stats(struct mm_device *, unsigned *free_count, uint64_t *reuses);
/* P3 tests: the device's pass cache directly (put a buffer, take one of `size`); with mm_cache_mutation set the
 * ownership checks are off (the twin) */
void mm_device_bo_cache_put_test(struct mm_device *, struct mm_bo *);
bool mm_device_bo_cache_take_test(struct mm_device *, uint64_t size, struct mm_bo *);
void mm_device_bo_cache_disown_test(struct mm_device *, uint64_t gpu);
extern unsigned mm_cache_mutation; /* P4: 8 = every sync is put down to its pass naming no ranges (the sync-why twin) */

#ifdef __cplusplus
}
#endif
#endif /* MM_DEVICE_H */
