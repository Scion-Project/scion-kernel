/* SPDX-License-Identifier: MIT */
/*
 * The Metal objects, beside their ABI: what the frontend's dispatch, mmtest and the host tests ask of them, and the
 * tests' twins (a mutation is 0 in every build that ships).
 */
#ifndef MM_OBJECTS_H
#define MM_OBJECTS_H

#include <stdbool.h>
#include <stdint.h>

#include "mm_device.h"
#include "mm_pass.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Metal's swizzle of a texture just made (native-metal/src/texture, beside the ABI; the frontend's dispatch looks it up). */
struct NmbTexture;
bool mm_texture_swizzle(struct NmbTexture *, uint64_t swizzle);

/* gpuResourceID of a texture and of a sampler, beside the ABI too: what a program writes into an argument buffer. From
 * then on the driver finds the object by it (native-metal/src/memory/named.h). */
struct NmbSampler;
uint64_t mm_texture_resource_id(struct NmbTexture *);
uint64_t mm_sampler_resource_id(struct NmbSampler *);

/* Queues (native-metal/src/queue). The watchdog: a wait for a command buffer to be scheduled or completed, from any thread but its
 * queue's own, that sees the queue make no progress for MM_WATCHDOG_S seconds (5; 0 never) logs the queue's threads,
 * marks the process (the refusal hook) and _exit(70)s (MTL2_NATIVE_FAILED_EXIT=0: logs and waits on). Tests set the
 * bound here. */
void mm_queue_watchdog_seconds(double seconds);
/* Queues not yet freed (a queue whose last reference went in one of its handlers is freed by its threads as they leave) */
unsigned mm_queues_alive(void);
/* Test only: mutation twins of the P1 fixes (tests/test_queue.c); 0 in every build that ships */
enum {
   MM_QM_RELEASE_WAITS = 1,        /* a command buffer's release waits for it to finish (P1's deadlock) */
   MM_QM_HANDLER_WAITS_BLOCK = 2,  /* a handler's wait for its own queue blocks as any thread's */
   MM_QM_UNREF_JOINS = 4,          /* a queue's last release on its own thread waits for its threads to leave */
   MM_QM_FLOW_AFTER_HANDLERS = 8,  /* a command buffer is retired for the submit thread only after its handlers */
   MM_QM_SKIP_GPU_WAIT = 16,       /* retirement does not wait for the GPU (the in-flight guard's twin) */
   MM_QM_SIGNALS_SYNCED = 32,      /* a command buffer whose only steps are event signals runs synced (P7's) */
   MM_QM_SUSPENDED_COUNTS = 64,    /* the watchdog counts the time its whole process did not run */
};
extern unsigned mm_queue_mutation;
/* The AIR function behind an nmb function (NULL: a built-in one), for the same host tools */
struct NmbFunction;
const struct mm_air_function *mm_function_air(const struct NmbFunction *);
/* Test only: P7's twin -- 1: an XR or YCbCr texture's shadow in the driver's write-combined memory, as before P7;
 * 2: in cached memory but neither cleaned after a load nor invalidated after a pass that writes it. */
extern unsigned mm_shadow_mutation;
/* Test only: P7's GPU blits twin -- 1: every blit stays on the CPU (copies and mipmaps included), as before P7. */
extern unsigned mm_gpu_blit_mutation;
/* Tests: blits made passes on the fake GPU too (which runs no shader: off, they stay on the CPU there) */
extern unsigned mm_gpu_blit_on_fake;
/* P7: the CPU work between passes since the process started: blits run on the CPU, blits made passes and the passes
 * they took, command buffers run synced */
struct mm_cpu_stats {
   uint64_t cpu_blits, gpu_blits, gpu_passes, synced;
};
void mm_objects_cpu_stats(struct mm_cpu_stats *out);
/* Tests: a texture's GPU address (its memory's first byte; a view's, its texture's level 0) */
struct NmbTexture;
uint64_t mm_objects_texture_base(const struct NmbTexture *);
/* P3: how many passes read differently from what the encoder wrote, before their submit and after their wait */
void mm_objects_pass_changes(uint64_t *before_submit, uint64_t *while_queued);

struct NmbDevice;
/* The encoder's pipeline under a render pipeline, for the host tests. */
struct NmbRenderPipeline;
struct mm_pipeline *mm_objects_pipeline(struct NmbRenderPipeline *);
/* A render encoder's pass so far, for the host tests. */
struct NmbEncoder;
void mm_objects_encoder_stats(struct NmbEncoder *, struct mm_pass_stats *);
/* AFBC (on unless MM_AFBC=0, native-metal/src/texture/afbc.c): textures made AFBC, demoted to linear before a CPU blit (never used by the GPU),
 * and CPU blits refused (on one the GPU had used); process-wide. mm_objects_texture_is_afbc: its image is AFBC. */
struct mm_afbc_stats {
   uint64_t made, demoted, refused;
   /* MM_AFBC_ZERO (on by default): textures whose headers were zeroed at creation, and the bytes; and textures made
    * linear instead because their memory had no CPU mapping to zero them through */
   uint64_t zeroed, zeroed_bytes, unmapped;
};
void mm_objects_afbc_stats(struct mm_afbc_stats *);
struct NmbTexture;
bool mm_objects_texture_is_afbc(const struct NmbTexture *);
/* A texture's image (its TEXTURE descriptor), for the host tests. */
const struct mm_image *mm_objects_texture_image(const struct NmbTexture *);
/* The GPU under a device (mmtest prints its id). */
struct mm_gpu *mm_objects_gpu(struct NmbDevice *);
/* An extended-range texture over a buffer (N11, native-metal/src/held): its RGBA16Float shadow and what its conversions did --
 * passes before which the buffer was read (loads) and rows that differed and were converted, passes after which the
 * shadow was written back (stores), and the microseconds each side took. False for any other texture. */
struct mm_xr_stats {
   uint64_t loads, rows_converted, stores, load_us, store_us;
   uint64_t rows_stored, store_ranges; /* a two-plane YCbCr store's rows written (changed ones only) and cache ranges */
   /* P7: the shadow's memory is cached (the process's own pages, imported), and the bytes of it a load cleaned */
   bool shadow_cached;
   uint64_t shadow_cleaned;
   uint64_t gpu_loads, gpu_stores;      /* G1: conversions made passes (held/conv.h), each one pass (a store one or two) */
};
/* G1: 1 keeps the held formats' conversions on the CPU (MM_CPU_SHADOWS=1), 0 makes them GPU passes; -1 (the start):
 * read from the environment at the first conversion. Tests set it. */
extern int mm_cpu_shadows;
/* G1: the GPU conversions' lookup atlas (held/conv.h, MM_CONV_LUT_W x MM_CONV_LUT_H), from the CPU path's tables */
void mm_conv_lut_fill(uint16_t *atlas);
/* G1: conversion passes encoded, process-wide: loads, stores (passes), and conversions left on the CPU for a texture
 * whose planes the GPU cannot take (an address or pitch a linear image refuses) */
void mm_conv_counts(uint64_t *loads, uint64_t *stores, uint64_t *cpu_fallbacks);
/* G1, for the tests: a held texture's conversion passes as the driver makes them -- the keys (held/conv.h), the push
 * words, each store pass's size, and the textures they bind (GPU address, bytes a row, size, MTLPixelFormat) */
struct mm_conv_info {
   uint8_t load[24], store[2][24]; /* struct mm_conv_key */
   unsigned nr_store;
   uint32_t push[4], store_w[2], store_h[2];
   struct mm_conv_view { uint64_t gpu, pitch, w, h, format; } shadow, a, b;
};
bool mm_objects_texture_conv(struct NmbTexture *, struct mm_conv_info *);
struct NmbCommandBuffer;
/* A command buffer's passes, and whether it ran synced (each pass waited for, the CPU between them) */
unsigned mm_objects_command_buffer_passes(const struct NmbCommandBuffer *, bool *ran_synced);
bool mm_objects_texture_xr(struct NmbTexture *, void **shadow, uint64_t *shadow_gpu, uint64_t *shadow_pitch,
                           struct mm_xr_stats *stats);
/* The ranges the CPU's cache maintenance of such a texture covers around a conversion (N12): its colour plane's rows,
 * and a two-plane RGB10A8_2P_XR10 texture's alpha plane's rows; 0 for any other texture. */
unsigned mm_objects_texture_xr_ranges(struct NmbTexture *, struct mm_range out[2]);
/* The device's AIR shaders: compiled here, loaded from the disk cache, written to it (mmtest, the tests). */
void mm_objects_shader_stats(struct NmbDevice *, unsigned *compiled, unsigned *hits, unsigned *stores);
void mm_objects_bo_cache_stats(struct NmbDevice *, struct mm_bo_cache_stats *);
/* P5: the device's mm_draw_stats (every ended pass's) */
void mm_objects_draw_stats(struct NmbDevice *, struct mm_draw_stats *);
void mm_objects_res_cache_stats(struct NmbDevice *, struct mm_bo_cache_stats *);
/* N13: recycled texture memory zeroed before a first use that reads it (textures, bytes), and textures whose first use
 * wrote all of it (a whole-target clear or store, a full replace), nothing zeroed */
void mm_objects_texture_zero_stats(struct NmbDevice *, uint64_t *zeroed, uint64_t *zeroed_bytes, uint64_t *overwritten);
void mm_objects_bo_cache_limit(struct NmbDevice *, uint64_t bytes);
/* P3 tests: the device's encoder device (its pools and pass cache) */
struct mm_device *mm_objects_mm_device(struct NmbDevice *);
/* P3: both caches (pass buffers, recycled resources) given back to the kernel now; `why` is logged. The bytes. */
uint64_t mm_objects_trim(struct NmbDevice *, const char *why);
/* P3: after `ms` without a commit the caches are given back (0: never; default MM_IDLE_TRIM_MS or 3000) */
void mm_objects_idle_trim_ms(struct NmbDevice *, unsigned ms);
/* P8: what an idle trim keeps of the pass cache and the resource cache, newest first (default MM_IDLE_KEEP_KIB, or
 * MM_IDLE_KEEP_*_DEFAULT); memory pressure gives back all. */
void mm_objects_idle_keep(struct NmbDevice *, uint64_t pass_bytes, uint64_t resource_bytes);
extern unsigned mm_idle_keep_mutation; /* 1: an idle trim keeps nothing (P3's); 2: it keeps the deep floors (P8's) */
/* P9: after `ms` without a commit (0: never), a second trim to these floors (MM_IDLE_DEEP_MS, MM_IDLE_DEEP_KEEP_KIB) */
void mm_objects_idle_deep(struct NmbDevice *, unsigned ms, uint64_t pass_bytes, uint64_t resource_bytes);
uint64_t mm_objects_trims_deep(struct NmbDevice *);
/* MM_IDLE_HEAP (read at device open; this sets it for a test): the deep idle trim, mm_objects_trim (memory pressure)
 * and mm_objects_background also give the tiler heap back. mm_objects_background: what the driver does when an app or
 * an extension enters the background (both caches and the heap; 0 and nothing with the switch off); the times. */
void mm_objects_idle_heap(struct NmbDevice *, bool on);
uint64_t mm_objects_background(struct NmbDevice *);
uint64_t mm_objects_backgrounds(struct NmbDevice *);
/* the resource cache's size, and the idle trims' floors: the first keeps a close's worth of textures (P9; P8 kept
 * 8 MiB and a close after a few seconds' sit made 50 to 80 textures again), the deep one what P8's did */
#define MM_RES_CACHE_LIMIT_DEFAULT (48ull << 20)
#define MM_IDLE_KEEP_PASS_DEFAULT (16ull << 20)
#define MM_IDLE_KEEP_RES_DEFAULT (48ull << 20)
#define MM_IDLE_DEEP_MS_DEFAULT 60000u
#define MM_IDLE_DEEP_KEEP_PASS_DEFAULT (16ull << 20)
#define MM_IDLE_DEEP_KEEP_RES_DEFAULT (8ull << 20)
/* P3: trims so far: on idle, on memory pressure, and their bytes */
void mm_objects_trim_stats(struct NmbDevice *, uint64_t *idle, uint64_t *pressure, uint64_t *bytes);
/* P4: why imported memory went through the processors' caches (bytes so far, by reason), and the largest one buffer's
 * part of one segment's maintenance with its reason. Before the submit: a pass that could not name its ranges
 * (everything), a buffer that is not an IOSurface (plain), an IOSurface this process's CPU can reach (contents), one
 * under 1 MiB, one the CPU wrote since its last clean (a new import, replaceRegion). After the wait: everything, plain,
 * CPU-reachable, and an IOSurface's first MO_GPU_ONLY_AFTER writes. Mutually exclusive: the bytes sum to what the
 * driver asked the kernel side to maintain. */
enum mm_sync_why {
   MM_SYNC_BEFORE_ALL,
   MM_SYNC_BEFORE_PLAIN,
   MM_SYNC_BEFORE_EXPOSED,
   MM_SYNC_BEFORE_SMALL,
   MM_SYNC_BEFORE_DIRTY,
   MM_SYNC_AFTER_ALL,
   MM_SYNC_AFTER_PLAIN,
   MM_SYNC_AFTER_EXPOSED,
   MM_SYNC_AFTER_FIRST_WRITES,
   MM_SYNC_WHYS
};
extern const char *const mm_sync_why_names[MM_SYNC_WHYS];
void mm_objects_sync_why(struct NmbDevice *, uint64_t out[MM_SYNC_WHYS]);
/* P8: the largest bytes one buffer was maintained for in one sync since the last perf line, and the use that named
 * most of them (kind, slot, its bytes in the buffer as size, the use's own bytes as big) */
void mm_objects_sync_largest(struct NmbDevice *, uint64_t *bytes, struct mm_range *use, bool reset);
/* P10b: where a frame's time went. For each command buffer with passes, from mmd_command_buffer_new: to its commit
 * (the application's frame and the encoding), queued (to the submit thread), cache sync (the cleaning before its
 * submits), submits (the SUBMIT ioctls, to scheduled: StarbiteMali runs one chain at a time and a SUBMIT finishes the
 * chain before it, so this holds GPU time too), scheduled to done (scheduled handlers, the GPU, the completion thread's wake), new to
 * done, the gap since the last such commit, waitUntilScheduled on it; and the encoding thread's driver calls while it
 * was encoded: kernel buffers made, memory imported, pipelines compiled. p50/p95/max in ms, commit gaps in refreshes
 * (60 Hz), the three longest gaps whole. reset: start a new interval (the perf line does). mm_timing_mutation 1: the
 * scheduled time not taken (scheduled to done folded into submits). */
enum { MM_FT_ENCODE, MM_FT_QUEUED, MM_FT_SYNC, MM_FT_SUBMIT, MM_FT_GPU, MM_FT_TOTAL, MM_FT_INTERVAL, MM_FT_WAIT, MM_FT_CREATE,
       MM_FT_IMPORT, MM_FT_COMPILE, MM_FT_PHASES };
extern const char *const mm_ft_names[MM_FT_PHASES];
struct mm_frame_record {
   float ms[MM_FT_PHASES];
   uint16_t creates, imports, compiles, passes;
};
struct mm_frame_timing {
   unsigned n;
   float p50[MM_FT_PHASES], p95[MM_FT_PHASES], max[MM_FT_PHASES];
   unsigned vsyncs[4]; /* commit gaps: under half a refresh, 1, 2, 3 or more */
   unsigned passes_p50, passes_max;
   unsigned nslow;
   struct mm_frame_record slow[3];
};
void mm_objects_frame_timing(struct NmbDevice *, struct mm_frame_timing *out, bool reset);
extern unsigned mm_timing_mutation;
/* Tests only: 1 cleans what a texture reads of a plain import only the first time (P10's way, reverted: #570), the
 * twin of the missed-write tests (CPU writes the driver is not told of must be cleaned in the next frame) */
extern unsigned mm_tex_once_mutation;
/* Emits the driver's per-frame kernel call & sync summary line through mm_log (automatic every 10 s on phone). */
void mm_objects_perf_report(struct NmbDevice *);

#ifdef __cplusplus
}
#endif
#endif /* MM_OBJECTS_H */
