/* SPDX-License-Identifier: MIT */
/* The device, the memory it keeps for reuse, and the counters of the log's report. */
#ifndef NM_DEVICE_H
#define NM_DEVICE_H

#include "objects.h"

#if defined(__APPLE__)
#include <dispatch/dispatch.h>
#endif

struct mo_conv_dev;
struct mo_gpu_blit;

/* P10b: the driver calls a thread made while it encoded a command buffer (from mmd_command_buffer_new to its commit):
 * kernel buffers made (a resource cache miss), memory imported, pipelines compiled -- milliseconds and counts */
struct mo_costs {
   double create, import, compile;
   unsigned creates, imports, compiles;
};

struct mo_res_cache {
   pthread_mutex_t lock;
   struct mm_bo *bos;
   unsigned count, cap;
   uint64_t bytes, limit;
   uint64_t creates, reuses, trims;
   /* N13: recycled texture memory zeroed before a first use that reads it (textures, bytes), and textures whose first
    * use overwrote all of it so that nothing was zeroed */
   uint64_t zeroed, zeroed_bytes, overwritten;
};

struct NmbDevice {
   struct mm_fake_gpu *fake;
   struct mm_gpu *gpu;
   struct mm_device *dev;
   /* nmb_device_work_stats: render and compute pipelines made (count, total and longest microseconds, failed) */
   pthread_mutex_t stats_lock;
   uint64_t pipelines, pipeline_us, pipeline_max_us, pipelines_failed;
   double perf_t0;
   uint64_t perf_frames;
   struct mm_drm_stats perf_last;
   struct mm_draw_stats perf_draw_last; /* P5: the encode line */
   pthread_mutex_t imports_lock;
   NmbBuffer *imports_head;
   /* P4: bytes of imported memory maintained, by reason (under imports_lock), what the last perf line saw, and the
    * largest one buffer's share of one segment since then */
   uint64_t sync_why[MM_SYNC_WHYS], sync_why_last[MM_SYNC_WHYS];
   uint64_t sync_why_max;
   unsigned sync_why_max_k;
   struct mm_range sync_why_max_use; /* P8: the use that gave the largest one most of its bytes */
   /* P10b: each finished command buffer with passes since the last perf line (stats_lock), and the last such commit */
   struct mm_frame_record *ft;
   unsigned ft_n, ft_cap, ft_dropped;
   double ft_last_commit;
   struct mo_res_cache res_cache;
   struct mo_conv_dev *conv; /* G1: the conversion passes' atlas and pipelines (mo_conv_dev_get) */
   NmbTexture *null_texture; /* mo_null_image: what a texture slot the draw or dispatch leaves unbound reads */
   struct mo_gpu_blit *gpu_blit; /* P7: blits as passes (mo_gpu_blit_get), made at the first */
   NmbTexture *null_texture_3d; /* ... and a slot the function declares a texture3d */
   NmbTexture *null_texture_cube; /* ... and a slot it declares a texturecube */
   struct mm_image *null_image;
   struct mm_image *null_image_3d;
   struct mm_image *null_image_cube;
   /* Its queues alive. A device released while one is (a handler that drops the last references to its command
    * buffer, queue and device: the queue's threads still run) goes when the last of them does (mo_device_queue_gone). */
   pthread_mutex_t life_lock;
   unsigned live_queues;
   bool release_pending;
   /* P3: the caches given back after a while without a commit (trim thread, started at the first commit) and on
    * the system's memory pressure (Darwin: a dispatch source) */
   pthread_mutex_t trim_lock;
   pthread_cond_t trim_cond;
   pthread_t trim_thread;
   bool trim_started, trim_stop;
   unsigned trim_stage; /* P9: 0 none since the last commit, 1 the idle trim, 2 the deep one */
   unsigned idle_trim_ms;
   uint64_t idle_keep_pass, idle_keep_res; /* P8: what an idle trim keeps of each cache (newest first) */
   /* P9: and after a longer sit, a second trim to smaller floors (a close after a few seconds' sit made its 50 to 80
    * textures again when the first trim kept 8 MiB of a 31 MiB resource cache) */
   unsigned idle_deep_ms;
   uint64_t deep_keep_pass, deep_keep_res;
   double last_commit;
   uint64_t trims_idle, trims_pressure, trimmed_bytes, trims_deep;
   /* MM_IDLE_HEAP=1 (off by default): the tiler heap is given back at the deep idle trim, at memory pressure and when
    * the process enters the background; the next render pass makes it again (METAL-MEMORY.md) */
   bool idle_heap;
   uint64_t backgrounds, heap_given_bytes;
#if defined(__APPLE__)
   dispatch_queue_t pressure_q;
   dispatch_source_t pressure;
   bool background_observed;
#endif
};

/* P7: the completion thread's CPU work between passes, for the perf line's "cpu between passes": XR and YCbCr
 * conversions, blits, and command buffers run synced (each waits for every earlier one, then at each blit). */
enum { MO_CPU_LOAD, MO_CPU_STORE, MO_CPU_BLIT, MO_CPU_KINDS };

struct mo_cpu_work {
   pthread_mutex_t lock;
   uint64_t n[MO_CPU_KINDS], us[MO_CPU_KINDS], bytes[MO_CPU_KINDS], synced, wc_stores;
   uint64_t gpu_blits, gpu_passes; /* P7: blits made passes, and the passes they took */
   /* P7 (the close path: phone 1's render thread 1.0-1.5 s of each 3 s close in waitUntilScheduled): why command
    * buffers ran synced (a blit, an event op, an XR or YCbCr store), how long the submit thread waited for the earlier
    * ones to complete before each, and how long it then ran them (their passes waited for, their CPU steps) */
   uint64_t synced_blits, synced_events, synced_xr, flow_wait_us, synced_run_us;
   uint64_t signals_after; /* P8: command buffers whose signals came after their passes, not synced */
   uint64_t longest_us;
   char longest[96];
   /* MM_PASS_MERGE: render encoders begun on the attachments of a pass of the last MO_MERGE_WINDOW (candidates), and of
    * those the ones merged into it (or, count only, that would be) and the pixels whose writeback and reload that
    * saved; the ones not, by why (mo_merge_why_names) */
   uint64_t merge_candidates, merged, merged_px, merge_not[9]; /* MO_MERGE_WHYS_N */
   unsigned merge_told; /* refusals described in the log (the first MO_MERGE_TELL) */
};
#define MO_MERGE_WHYS_N 9

#define MO_LINEAR_ALIGN 64 /* a texture's base and rows over a buffer or a surface: what the driver's own use */
#define MO_MAX_TEXTURE_SIDE 16384
#define MO_THREADS_PER_GROUP 256 /* compute: Bifrost runs 256 threads a workgroup at any register count */

/* -- device.c -- */

void mo_device_queue_gone(NmbDevice *d);

/* -- cache.c -- */

bool mo_bo_take(NmbDevice *d, uint64_t min_bytes, bool need_zero, const char *name, struct mm_bo *out,
                bool *recycled);
void mo_bo_put(NmbDevice *d, struct mm_bo *bo);
uint64_t mo_trim_keep(NmbDevice *d, const char *why, uint64_t keep_pass, uint64_t keep_res);
uint64_t mo_heap_give_back(NmbDevice *d, const char *why);
void mo_res_cache_finish(NmbDevice *d);

/* -- trim.c -- */

void mo_trim_commit(NmbDevice *d);
void mo_trim_stop(NmbDevice *d);

/* -- report.c -- */

extern _Thread_local struct mo_costs mo_tls_costs;
extern struct mo_cpu_work mo_cpu;
extern const char *const mo_merge_why_names[MO_MERGE_WHYS_N];
void mo_cpu_note(unsigned kind, double t0, uint64_t bytes, const char *what, uint64_t w, uint64_t h, uint64_t format);
void mo_perf_tick(NmbDevice *d, bool force, bool count_frame);
void mo_sync_why_add(NmbDevice *d, unsigned k, uint64_t bytes, const struct mm_range *use);

/* -- work.c -- */

void mo_count_pipeline(NmbDevice *d, double t0, bool made);

#endif /* NM_DEVICE_H */
