/* SPDX-License-Identifier: MIT */
/*
 * mali-metal: a native Metal driver for the Galaxy S9's Mali-G72 (Bifrost v6, job manager), M0.
 *
 * The driver's own C interface below the Metal ABI is native-metal/include, which every GPU's back end implements: the
 * GPU (where buffers and submissions go), the render-pass encoder (here Metal's render pass and draws as Bifrost job
 * chains and a framebuffer descriptor) and the pipeline/texture/sampler objects it encodes from. This header adds what
 * only the Mali has: its ids, the fake GPU, and what the tests and mmtest ask about its jobs. The Metal ABI itself is
 * the bridge's nmb_* ABI (tools/ios27/metal2/bridge/NativeMetalObjects.h) under the prefix mmd_*, in native-metal/src;
 * nothing in the frontend changes shape when the per-process switch picks this driver instead of metal2vulkan.
 *
 * Plain C11; the Mesa types stay inside src/ (built with -DPAN_ARCH=6 against Mesa's genxml packers).
 */
#ifndef MALI_METAL_H
#define MALI_METAL_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "mm_device.h"
#include "mm_gpu.h"
#include "mm_image.h"
#include "mm_log.h"
#include "mm_objects.h"
#include "mm_pass.h"
#include "mm_pipeline.h"
#include "mm_shader.h"

#ifdef __cplusplus
extern "C" {
#endif

/* GPU_ID as Mesa 26.2.6 takes it (product id << 16 | revision): Mali-G72, the Exynos 9810's, as the phone's kernel
 * answers GPU_PROD_ID 0x6221 and GPU_REVISION 0x0010 (r0p1: VERSION_MAJOR 15:12, VERSION_MINOR 11:4, STATUS 3:0).
 * Mesa looks models up by product id; the revision only gates anisotropic filtering (from r0p3), which is refused. */
#define MM_G72_GPU_ID 0x62210010ull
/* TILER_FEATURES of the G72: bin size log2 9, max levels 8 (what panfrost reads from the register). */
#define MM_G72_TILER_FEATURES 0x809u

#define MM_FAKE_MAX_BOS 4096
#define MM_FAKE_MAX_SUBMITS 64 /* the submission log keeps the last 64: submits[(n - 1) % 64] for submission n */

struct mm_fake_submit {
   uint64_t vtc_jc, frag_jc;
};

struct mm_fake_gpu {
   struct mm_gpu gpu;
   struct mali_va *va;
   struct mm_bo bos[MM_FAKE_MAX_BOS];
   bool live[MM_FAKE_MAX_BOS];
   unsigned nr_bos;
   struct mm_fake_submit submits[MM_FAKE_MAX_SUBMITS];
   unsigned nr_submits;
   uint64_t bytes_live;
   /* the queue's submit and completion threads submit and wait while a render thread makes and frees buffers */
   pthread_mutex_t lock;
   /* P8 tests: while held, a wait for a submission does not return (a GPU still running) */
   bool held;
   pthread_cond_t released;
};
void mm_fake_gpu_hold(struct mm_fake_gpu *, bool held);

struct mm_gpu *mm_drm_gpu_open(void);
void mm_drm_gpu_close(struct mm_gpu *);

struct mm_fake_gpu *mm_fake_gpu_new(void);
void mm_fake_gpu_destroy(struct mm_fake_gpu *);
/* The buffer that holds [va, va + size), or NULL. */
const struct mm_bo *mm_fake_gpu_find(const struct mm_fake_gpu *, uint64_t va, uint64_t size);
/* The CPU address of a GPU address inside a live buffer, or NULL. */
void *mm_fake_gpu_cpu(const struct mm_fake_gpu *, uint64_t va, uint64_t size);
/* Test only: the mutation twins of P5's bounded constant copies. 1: every constant buffer's air.buffer_size
 * forgotten (the copy is the rest of the buffer again); 2 (P7): the extents of the NIR's loads neither made, stored,
 * read nor brought into an older cache entry (a constant buffer read through a pointer copied whole again). 0 in
 * every build that ships */
extern unsigned mm_ubo_mutation;
/* P6's twins: 1, a draw's buffers synced whole again (every binding, the rest of each buffer from its offset); 2, its
 * vertex buffers not named at all (the GPU's reads uncovered) */
extern unsigned mm_sync_mutation;
/* P8's twins: 1, a vertex function's device buffer synced whole again (its extents ignored); 2, the extents neither
 * made, stored nor brought into an older cache entry */
extern unsigned mm_dev_mutation;
/* P6's twin: 1, a recycled pass buffer zeroed whole as it is taken (the old way) */
extern unsigned mm_zero_mutation;
/* The words of a dispatch's job, for the tests: the COMPUTE job, its thread storage and its driver table. */
struct mm_dispatch_report {
   uint64_t job, thread_storage, table, wls, scratch;
   uint32_t wls_size, wls_instances, wls_total;
};
bool mm_pass_dispatch_report(const struct mm_pass *, unsigned dispatch, struct mm_dispatch_report *);
/* After the GPU ran a pass: each job of a chain as the GPU left its header (exception status 0x01 = done, 0 = never
 * run; a fault's code otherwise), walked from the chain's first job through the pass's own descriptors. */
struct mm_job_report {
   uint64_t gpu;
   uint32_t type, index, exception, first_incomplete;
   uint64_t fault, next;
   uint32_t words[4]; /* the header's bytes 16..31 (type, index, dependencies, next): the GPU writes only 0..15 */
};
/* P3: a job header's bytes 16..31 as the encoder left them */
struct mm_job_expect {
   uint64_t gpu;
   uint32_t words[4];
};
unsigned mm_pass_job_reports(const struct mm_pass *, uint64_t first_job, struct mm_job_report *out, unsigned max);
const char *mm_exception_name(uint32_t status);
/* N1d (--verbose): what the GPU left in the pass's descriptors -- FBD, fragment job, tiler context and heap, the first
 * draws' positions -- as the CPU reads them after the wait. */
void mm_pass_dump(const struct mm_pass *, FILE *f);
/* N1d: WRITE_VALUE jobs (immediate 64) into a buffer of the driver's, into `import` (caller memory, 16 KiB aligned,
 * when not NULL), and into the job buffer itself; prints what the CPU reads back. 0: every value arrived. */
int mm_write_probe(struct mm_gpu *gpu, void *import, uint64_t import_size, FILE *f);
/* Render target 0 as the framebuffer descriptor names it (after mm_pass_end). */
struct mm_rt_report {
   uint64_t base;
   uint32_t row_stride, writeback_format, internal_format;
   bool write_enable;
};
bool mm_pass_rt_report(const struct mm_pass *, unsigned rt, struct mm_rt_report *out);
struct NmbDevice;
/* The fake GPU under a device opened with nmb_device_open("fake", ...): for the host tests' decoding. NULL otherwise. */
struct mm_fake_gpu *mm_objects_fake_gpu(struct NmbDevice *);

#ifdef __cplusplus
}
#endif
#endif
