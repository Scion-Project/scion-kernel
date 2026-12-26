/* SPDX-License-Identifier: MIT */
/*
 * Passes: a render pass and its draws, or a run of dispatches, encoded for the GPU.
 */
#ifndef MM_PASS_H
#define MM_PASS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "mm_gpu.h"
#include "mm_image.h"
#include "mm_pipeline.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Metal values the encoder understands directly (MTLLoadAction / MTLStoreAction / MTLPixelFormat subset). */
enum { MM_LOAD_DONT_CARE = 0, MM_LOAD_LOAD = 1, MM_LOAD_CLEAR = 2 };
/* MM_STORE_RESOLVE (MM_MSAA=1): MTLStoreActionMultisampleResolve -- the samples' average into the attachment's
 * resolve image, the multisampled image itself not kept */
enum { MM_STORE_DONT_CARE = 0, MM_STORE_STORE = 1, MM_STORE_RESOLVE = 2 };
enum { MM_PRIM_POINT = 0, MM_PRIM_LINE = 1, MM_PRIM_LINE_STRIP = 2, MM_PRIM_TRIANGLE = 3, MM_PRIM_TRIANGLE_STRIP = 4 };

/* A colour attachment: its image (NULL: none), load and store actions, clear colour. A memoryless image takes a
 * clear or don't-care load and a don't-care store only (Metal's rule). */
struct mm_pass_color {
   struct mm_image *image;
   uint32_t load, store; /* MM_LOAD_*, MM_STORE_* */
   float clear[4];
   struct mm_image *resolve; /* MM_MSAA=1, MM_STORE_RESOLVE: the one-sample image the samples' average is written to */
};

/* MM_DEPTH=1: the depth or the stencil attachment (two images: Depth16Unorm or Depth32Float, and Stencil8). Its load
 * and store actions as a colour attachment's; a memoryless one (the tile buffer only) clears or does not care, and is
 * not stored. */
struct mm_pass_zs {
   struct mm_image *image; /* NULL: none */
   uint32_t load, store;   /* MM_LOAD_*, MM_STORE_* */
   float clear_depth;      /* the depth attachment's clear value, 0..1 */
   uint32_t clear_stencil; /* the stencil attachment's, its low 8 bits */
};

struct mm_pass_desc {
   struct mm_pass_color colors[MM_MAX_COLORS]; /* attachment 0 must be set, but in a pass with depth or stencil */
   uint32_t width, height;
   struct mm_pass_zs depth, stencil; /* MM_DEPTH=1 (off: a pass with either refuses) */
   /* MM_MSAA=1: 4 for a pass of four samples a pixel (0 or 1: one). Its attachments live in the tile buffer only
    * (memoryless images: cleared or not, never loaded or stored); a colour is written back through MM_STORE_RESOLVE. */
   uint32_t sample_count;
};

/* A draw's depth/stencil state, as the back end packed it (mm_state.h), the stencil reference values and the depth
 * bias (setDepthBias:slopeScale:clamp:). set false: Metal's default -- no test, no write. It acts only on what the
 * pass has: the depth function and write without a depth attachment, the stencil test without a stencil attachment,
 * are off. */
struct mm_draw_zs {
   bool set;
   struct mm_depth_stencil state;
   uint8_t reference_front, reference_back;
   float bias, slope_scale, bias_clamp;
};

/* A buffer a function reads as `constant` (Metal's buffer argument table, one per stage): a uniform buffer to Bifrost.
 * gpu 0 (setBytes:) or an address off 16 bytes copies cpu's bytes into the pass; otherwise the buffer is read in place. */
#define MM_MAX_BUFFERS 31
/* ... and its sampler table (its textures': MM_MAX_TEXTURES of mm_driver.h) */
#define MM_MAX_SAMPLERS 16
struct mm_buffer_binding {
   uint64_t gpu;
   const void *cpu;
   uint32_t size; /* 0: not bound */
};

struct mm_draw {
   struct mm_pipeline *pipeline;
   uint32_t primitive; /* MM_PRIM_* */
   uint32_t vertex_start, vertex_count; /* indexed: vertex_count is the index count, vertex_start unused */
   uint64_t vertex_buffers[4]; /* GPU addresses (Metal setVertexBuffer:offset: resolved) */
   uint64_t vertex_buffer_size[4];
   const void *vertex_bytes[4]; /* setVertexBytes: data the pass copies, where vertex_buffers[] is 0 */
   struct mm_image *textures[MM_MAX_TEXTURES];
   struct mm_sampler *samplers[MM_MAX_SAMPLERS];
   uint32_t texture_count, sampler_count;
   struct mm_image *vs_textures[MM_MAX_TEXTURES];
   struct mm_sampler *vs_samplers[MM_MAX_SAMPLERS];
   uint32_t vs_texture_count, vs_sampler_count;
   double viewport[6]; /* MTLViewport: x, y, width, height, znear, zfar (width 0: the whole target) */
   uint32_t scissor[4]; /* x, y, width, height (width 0: none) */
   struct mm_buffer_binding buffers[2][MM_MAX_BUFFERS]; /* [0] vertex, [1] fragment, by Metal buffer index */
   /* Indexed draws: index_size 2 or 4 (0: not indexed). The indices are read on the CPU for their range (Metal's
    * shared buffers are mapped), as PanVK's STARBITE_PANVK_CPU_DIRECT path; strips restart at the all-ones index. */
   uint32_t index_size;
   uint64_t index_gpu;
   const void *index_cpu;
   int32_t base_vertex;
   /* Instanced draws (CoreAnimation's path_blit, buffer_image_blit and image_rect_blit vertex functions read
    * [[instance_id]]): 0 or 1 is one instance; the base is Metal's baseInstance, added to [[instance_id]] by the
    * front end (FAU word 7). */
   uint32_t instance_count, base_instance;
   /* setCullMode: and setFrontFacingWinding: */
   bool cull_front, cull_back, front_ccw;
   /* setBlendColor: (FAU words 0-3 of the fragment function, read by a blend shader) */
   float blend_color[4];
   /* Optional bitmask of valid indices in buffers[0..1] (the object layer's fast path avoids copying/scanning unused slots). */
   bool buffer_mask_valid;
   uint32_t buffer_mask[2];
   /* MM_DEPTH=1, a pass with a depth or a stencil attachment: the draw's own RENDERER_STATE with this state */
   struct mm_draw_zs zs;
};

struct mm_pass *mm_pass_begin(struct mm_device *, const struct mm_pass_desc *);
bool mm_pass_draw(struct mm_pass *, const struct mm_draw *);
/* Ends the pass: the vertex/tiler chain (0 when the pass drew nothing) and the fragment chain. The pass's
 * descriptors stay alive (and readable for the tests) until mm_pass_destroy. */
bool mm_pass_end(struct mm_pass *, uint64_t *vtc_jc, uint64_t *frag_jc);
void mm_pass_destroy(struct mm_pass *);
/* As mm_pass_destroy; GPU_DONE (its jobs completed cleanly, or never ran): its buffers go to the device's cache for the
 * next passes instead of back to the kernel (N11). */
void mm_pass_destroy_done(struct mm_pass *, bool gpu_done);
/* What the pass encoded, for the tests and the pass log. */
struct mm_pass_stats {
   uint32_t draws, jobs, descriptor_bytes, tile_size, tiler_hierarchy_mask;
   uint64_t fbd, tiler_ctx, tiler_heap, sample_positions;
   uint64_t frame_shader; /* the colour load's pre-frame shader (MTLLoadActionLoad), 0: none */
   uint32_t frame_shaders_compiled; /* the device's, so far (one per kind of load) */
   uint64_t zs_frame_shader; /* the depth/stencil load's pre-frame shader, 0: none */
   uint32_t zs_states;       /* RENDERER_STATEs made for draws' depth/stencil state (one a run of equal draws) */
};
void mm_pass_get_stats(const struct mm_pass *, struct mm_pass_stats *);
void mm_pass_draw_stats(const struct mm_pass *, struct mm_draw_stats *);
/* A pass whose jobs the GPU did not finish, decoded enough to say which job of which draw (always, not MM_VERBOSE's
 * dump): the chains' jobs by type and exception status, the first unfinished one and the draw it belongs to (its
 * pipeline's functions, vertex range, instances and their padded size, indices, primitive), the framebuffer and its
 * targets, the tiler heap and the polygon list. To mm_log, a line at a time; `what` names the pass. */
void mm_pass_hang_report(const struct mm_pass *, const char *what, uint64_t vtc_jc, uint64_t frag_jc);
/* MM_VERBOSE=1: a pass as it is given to the GPU */
void mm_pass_report_queued(const struct mm_pass *, FILE *f, uint64_t vtc_jc, uint64_t frag_jc);
/* MM_VERBOSE=1: what the GPU left of a pass it was given (its own words for it), after the wait */
void mm_pass_report(const struct mm_pass *, FILE *f, uint64_t vtc_jc, uint64_t frag_jc);
/* The tests: the next unfinished pass is reported again. */
void mm_hang_report_rearm(void);
/* A dispatch that is a part of a bigger grid, whose groups are not all alike (native-metal/src/encode/pieces.h). What a
 * kernel asks about places and the grid is the whole grid's; its groups, and how big they are, are the part's. */
struct mm_grid_piece {
   uint32_t first_group[3], first_thread[3]; /* where the part begins */
   uint32_t all_groups[3], all_threads[3];   /* the whole grid */
   bool follows; /* the dispatch before is a part of the same grid: nothing has to wait between them */
};
/* whether mm_pass_dispatch takes them; if not, ->piece is never set */
bool mm_dispatch_takes_pieces(void);
struct mm_dispatch {
   const struct mm_kernel *kernel;
   uint32_t groups[3];          /* threadgroups in the grid */
   uint32_t group_size[3];      /* threads in a threadgroup */
   uint32_t threadgroup_length; /* setThreadgroupMemoryLength:atIndex:0 */
   struct mm_buffer_binding buffers[MM_MAX_BUFFERS];
   struct mm_image *textures[MM_MAX_TEXTURES];
   struct mm_sampler *samplers[MM_MAX_SAMPLERS];
   uint32_t texture_count, sampler_count;
   struct mm_image *vs_textures[MM_MAX_TEXTURES];
   struct mm_sampler *vs_samplers[MM_MAX_SAMPLERS];
   uint32_t vs_texture_count, vs_sampler_count;
   uint32_t written; /* bit n: textures[n] is a texture the caller bound, one a kernel may write (MM_VISIBLE) */
   const struct mm_grid_piece *piece; /* NULL: it is the whole grid */
};
/* A compute pass: dispatches only, in one vertex/tiler chain of COMPUTE jobs, each after the one before (Metal's serial
 * dispatch). mm_pass_end gives that chain and no fragment chain. */
struct mm_pass *mm_compute_begin(struct mm_device *);
bool mm_pass_dispatch(struct mm_pass *, const struct mm_dispatch *);

/* The memory the pass reads and writes (its targets, the textures and buffers its draws name), for the caller's cache
 * maintenance of imported memory: overlapping or touching ranges merged, as many as it uses (N10.2: no limit but
 * memory's); *all only when that memory ran out (then sync everything). */
unsigned mm_pass_uses(const struct mm_pass *, const struct mm_range **ranges, bool *all);
/* MM_PASS_CHECKS=1 (or mm_verbose): snapshot each pass's job headers at end and check them before submit / after
 * wait. -1 reads MM_PASS_CHECKS lazily (default 0: off for production passes); tests set it. */
extern int mm_pass_checks;
/* P3: records every job header of the pass's chains as they are now (after mm_pass_end). False: out of memory (the
 * pass is then not checked). */
bool mm_pass_record_jobs(struct mm_pass *, uint64_t vtc_jc, uint64_t frag_jc);
/* Pass merging (MM_PASS_MERGE). mm_pass_same_targets: are the two render passes on the same colour attachments (memory,
 * level, format) and size? mm_pass_why_not_continue: NULL when PASS (ended) may take the draws of NEXT (just begun, no
 * draws): the same attachments (memoryless the same), none of NEXT's cleared, both passes' uses known; else why not
 * ("attachments", "state", "memoryless", "memoryless cleared", "clear", "uses"). mm_pass_uses_conflict: do A and B touch memory one of them writes (or is
 * either's use unknown)? mm_pass_continue: reopen PASS for more draws -- its load kept, NEXT's store and uses taken --
 * and destroy NEXT; the caller ends PASS again (mm_pass_end, mm_pass_record_jobs). False: refused, nothing changed.
 * mm_pass_continued: how many passes were merged into it. */
bool mm_pass_same_targets(const struct mm_pass *pass, const struct mm_pass *next);
const char *mm_pass_why_not_continue(const struct mm_pass *pass, const struct mm_pass *next);
bool mm_pass_uses_conflict(const struct mm_pass *a, const struct mm_pass *b);
bool mm_pass_continue(struct mm_pass *pass, struct mm_pass *next);
uint32_t mm_pass_continued(const struct mm_pass *pass);
/* its size, draws and attachments (memory, level, format, load and store actions as begun), for the log */
size_t mm_pass_describe_targets(const struct mm_pass *pass, char *out, size_t size);
/* MM_PASS_MERGE: -1 (the default) reads the environment at the first render encoder: 0 off, 1 count only (the perf
 * line's "pass merge" says what would merge and why not), 2 merge. Tests set it. */
extern int mm_pass_merge;
/* P3: how many recorded job headers read differently now (0 when none were recorded); `first` (when not NULL) says
 * which, as expected and as read. */
unsigned mm_pass_check_jobs(const struct mm_pass *, char *first, size_t first_size);
bool mm_pass_chain_faulted(const struct mm_pass *, uint64_t first_job);

#ifdef __cplusplus
}
#endif
#endif /* MM_PASS_H */
