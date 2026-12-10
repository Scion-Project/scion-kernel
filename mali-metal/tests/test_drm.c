/* SPDX-License-Identifier: MIT */
/*
 * The phone's backend (src/drm_gpu.c) against a stand-in kernel: starbite-drm's calls (drmOpenWithType, drmIoctl,
 * the sync objects, IMPORT_HOST) answered here the way StarbiteMali answers them, with the fake GPU's address space
 * as the kernel's memory. The frame of tests/test_objects.c goes through it; then the requests are checked: the
 * device's parameters, NOEXEC on every data buffer, IMPORT_HOST's 16 KiB rule, two SUBMITs per pass (the fragment
 * chain with PANFROST_JD_REQ_FS, waiting on the vertex/tiler chain's sync object), every live buffer in each list,
 * the chains decoded by pandecode, and nothing left open when the device goes.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "drm-uapi/panfrost_drm.h"
#include "mm_test.h"
#include "mmd_abi.h"
#include "xf86drm.h"

#define K_FD        K.fd
#define K_MAX_BOS   1536
#define K_MAX_SUBS  16
#define K_MAX_SYNCS 256

struct k_submit {
   uint64_t jc;
   uint32_t requirements, in_count, in0, out, bo_count;
   bool bos_ok, in_signalled;
};

static struct {
   struct mm_fake_gpu *mem;
   int fd; /* /dev/null's, as starbite-drm's */
   bool no_device, fail_submit;
   struct mm_bo bo[K_MAX_BOS];
   bool live[K_MAX_BOS], noexec[K_MAX_BOS], imported[K_MAX_BOS];
   unsigned nr_bos, params, bad, imports, misaligned;
   struct k_submit sub[K_MAX_SUBS];
   unsigned nr_subs;
   bool sync_live[K_MAX_SYNCS], sync_signalled[K_MAX_SYNCS];
   uint32_t nr_syncs;
   int64_t last_timeout;
   bool leave_jobs; /* the GPU ran nothing: job headers left as encoded */
} K;

static unsigned
k_live_bos(void)
{
   unsigned n = 0;
   for (unsigned i = 0; i < K.nr_bos; i++)
      n += K.live[i];
   return n;
}

static struct mm_bo *
k_bo(uint32_t handle)
{
   return handle && handle <= K.nr_bos && K.live[handle - 1] ? &K.bo[handle - 1] : NULL;
}

static bool
k_sync(uint32_t h)
{
   return h && h < K_MAX_SYNCS && K.sync_live[h];
}

int
drmOpenWithType(const char *name, const char *busid, int type)
{
   (void)busid;
   if (K.no_device || !name || strcmp(name, "panfrost") != 0 || type != DRM_NODE_RENDER) {
      errno = ENODEV;
      return -1;
   }
   K.fd = open("/dev/null", O_RDWR);
   return K.fd;
}

static uint32_t
k_new_handle(const struct mm_bo *bo, bool noexec, bool imported)
{
   if (K.nr_bos == K_MAX_BOS)
      return 0;
   K.bo[K.nr_bos] = *bo;
   K.live[K.nr_bos] = true;
   K.noexec[K.nr_bos] = noexec;
   K.imported[K.nr_bos] = imported;
   return ++K.nr_bos;
}

static int
k_submit(struct drm_panfrost_submit *s)
{
   if (K.fail_submit) {
      errno = EIO;
      return -1;
   }
   if (K.nr_subs == K_MAX_SUBS || !k_sync(s->out_sync))
      return K.bad++, errno = EINVAL, -1;
   struct k_submit *r = &K.sub[K.nr_subs++];
   const uint32_t *in = (const uint32_t *)(uintptr_t)s->in_syncs;
   const uint32_t *h = (const uint32_t *)(uintptr_t)s->bo_handles;
   *r = (struct k_submit){.jc = s->jc, .requirements = s->requirements, .in_count = s->in_sync_count,
                          .out = s->out_sync, .bo_count = s->bo_handle_count, .in_signalled = true};
   if (s->in_sync_count)
      r->in0 = in[0];
   for (unsigned i = 0; i < s->in_sync_count; i++)
      r->in_signalled &= k_sync(in[i]) && K.sync_signalled[in[i]];
   /* Every live buffer, each once. */
   r->bos_ok = s->bo_handle_count == k_live_bos();
   for (unsigned i = 0; i < s->bo_handle_count; i++) {
      r->bos_ok &= k_bo(h[i]) != NULL;
      for (unsigned j = 0; j < i; j++)
         r->bos_ok &= h[i] != h[j];
   }
   /* The chain runs to completion inside SUBMIT (StarbiteMali); the decode reads it from the kernel's memory. */
   struct mm_fake_gpu *m = K.mem;
   if (s->requirements & PANFROST_JD_REQ_FS) {
      if (m->nr_submits && !m->submits[m->nr_submits - 1].frag_jc)
         m->submits[m->nr_submits - 1].frag_jc = s->jc;
      else if (m->nr_submits < MM_FAKE_MAX_SUBMITS)
         m->submits[m->nr_submits++] = (struct mm_fake_submit){0, s->jc};
   } else if (m->nr_submits < MM_FAKE_MAX_SUBMITS) {
      m->submits[m->nr_submits++] = (struct mm_fake_submit){s->jc, 0};
   }
   /* The GPU marks each job it ran done in its header (exception status 0x01), as the driver checks after the wait. */
   for (uint64_t job = s->jc; job && !K.leave_jobs;) {
      uint32_t *hdr = mm_fake_gpu_cpu(m, job, 32);
      if (!hdr)
         break;
      hdr[0] = 0x01;
      uint64_t next;
      memcpy(&next, hdr + 6, sizeof(next));
      job = next == job ? 0 : next;
   }
   K.sync_signalled[s->out_sync] = true;
   return 0;
}

int
drmIoctl(int fd, unsigned long request, void *arg)
{
   if (fd != K_FD)
      return K.bad++, errno = EBADF, -1;
   if (request == DRM_IOCTL_PANFROST_GET_PARAM) {
      struct drm_panfrost_get_param *p = arg;
      K.params++;
      switch (p->param) {
      case DRM_PANFROST_PARAM_GPU_PROD_ID: p->value = 0x6221; return 0;
      case DRM_PANFROST_PARAM_GPU_REVISION: p->value = 0x0010; return 0; /* the phone's (N1, 9 December) */
      case DRM_PANFROST_PARAM_TILER_FEATURES: p->value = 0x809; return 0;
      /* what a kernel's threadgroup memory is sized by: the stand-in's own values, not read off the phone */
      case DRM_PANFROST_PARAM_SHADER_PRESENT: p->value = 0x3f3f3f; return 0;
      case DRM_PANFROST_PARAM_MAX_THREADS: p->value = 384; return 0;
      case DRM_PANFROST_PARAM_THREAD_MAX_WORKGROUP_SZ: p->value = 384; return 0;
      case DRM_PANFROST_PARAM_THREAD_FEATURES: p->value = 0x02000000 | 0x8000; return 0;
      default: return errno = EINVAL, -1;
      }
   }
   if (request == DRM_IOCTL_PANFROST_CREATE_BO) {
      struct drm_panfrost_create_bo *c = arg;
      struct mm_bo bo;
      const bool noexec = c->flags & PANFROST_BO_NOEXEC;
      if (c->flags & ~PANFROST_BO_NOEXEC)
         return K.bad++, errno = EINVAL, -1;
      if (!K.mem->gpu.ops->bo_new(K.mem->gpu.impl, c->size, !noexec, "kernel", &bo))
         return errno = ENOMEM, -1;
      c->handle = k_new_handle(&bo, noexec, false);
      c->offset = bo.gpu;
      return c->handle ? 0 : (errno = ENOMEM, -1);
   }
   if (request == DRM_IOCTL_PANFROST_MMAP_BO) {
      struct drm_panfrost_mmap_bo *m = arg;
      struct mm_bo *bo = k_bo(m->handle);
      if (!bo)
         return K.bad++, errno = ENOENT, -1;
      m->offset = (uintptr_t)bo->cpu; /* starbite-drm: the "offset" is the kernel's mapping */
      return 0;
   }
   if (request == DRM_IOCTL_PANFROST_GET_BO_OFFSET) {
      struct drm_panfrost_get_bo_offset *o = arg;
      struct mm_bo *bo = k_bo(o->handle);
      if (!bo)
         return K.bad++, errno = ENOENT, -1;
      o->offset = bo->gpu;
      return 0;
   }
   if (request == DRM_IOCTL_PANFROST_SUBMIT)
      return k_submit(arg);
   if (request == DRM_IOCTL_GEM_CLOSE) {
      struct drm_gem_close *c = arg;
      struct mm_bo *bo = k_bo(c->handle);
      if (!bo)
         return K.bad++, errno = ENOENT, -1;
      K.mem->gpu.ops->bo_free(K.mem->gpu.impl, bo);
      K.live[c->handle - 1] = false;
      return 0;
   }
   K.bad++;
   errno = ENOSYS;
   return -1;
}

int
drmCloseBufferHandle(int fd, uint32_t handle)
{
   struct drm_gem_close c = {.handle = handle};
   return drmIoctl(fd, DRM_IOCTL_GEM_CLOSE, &c);
}

int
starbite_drm_import_host(int fd, void *addr, uint64_t size, uint32_t *handle)
{
   struct mm_bo bo;
   if (fd != K_FD)
      return K.bad++, errno = EBADF, -1;
   K.imports++;
   if (((uintptr_t)addr | size) & 16383) {
      K.misaligned++;
      return errno = EINVAL, -1;
   }
   if (!K.mem->gpu.ops->bo_import(K.mem->gpu.impl, addr, size, "import", &bo))
      return errno = ENOMEM, -1;
   *handle = k_new_handle(&bo, true, true);
   return *handle ? 0 : (errno = ENOMEM, -1);
}

int
drmSyncobjCreate(int fd, uint32_t flags, uint32_t *handle)
{
   if (fd != K_FD || flags || K.nr_syncs + 1 >= K_MAX_SYNCS)
      return K.bad++, errno = EINVAL, -1;
   *handle = ++K.nr_syncs;
   K.sync_live[*handle] = true;
   K.sync_signalled[*handle] = false;
   return 0;
}

int
drmSyncobjDestroy(int fd, uint32_t handle)
{
   if (fd != K_FD || !k_sync(handle))
      return K.bad++, errno = EINVAL, -1;
   K.sync_live[handle] = false;
   return 0;
}

int
drmSyncobjWait(int fd, uint32_t *handles, unsigned num_handles, int64_t timeout_nsec, unsigned flags,
               uint32_t *first_signaled)
{
   K.last_timeout = timeout_nsec; /* absolute, CLOCK_MONOTONIC (starbite-drm's relative_timeout()) */
   (void)flags;
   (void)first_signaled;
   if (fd != K_FD)
      return K.bad++, errno = EBADF, -1;
   for (unsigned i = 0; i < num_handles; i++) {
      if (!k_sync(handles[i]))
         return K.bad++, errno = EINVAL, -1;
      if (!K.sync_signalled[handles[i]])
         return errno = ETIME, -1;
   }
   return 0;
}

static struct mm_fake_gpu *
kernel_memory(struct NmbDevice *d)
{
   (void)d;
   return K.mem;
}

static void
k_reset(void)
{
   if (K.mem)
      mm_fake_gpu_destroy(K.mem);
   memset(&K, 0, sizeof(K));
   K.fd = -1;
   K.mem = mm_fake_gpu_new();
}

static void
test_frame_on_drm(void)
{
   k_reset();
   mm_test_frame("panfrost", kernel_memory);

   CHECK(K.params == 7, "GET_PARAM: product, revision, tiler features, then cores and thread limits (%u)", K.params);
   CHECK(K.bad == 0, "%u requests the kernel would refuse", K.bad);
   CHECK(K.imports == 1 && K.misaligned == 0, "one IMPORT_HOST, 16 KiB aligned (%u, %u misaligned)", K.imports,
         K.misaligned);
   unsigned exec = 0, data = 0;
   for (unsigned i = 0; i < K.nr_bos; i++) {
      exec += !K.noexec[i];
      data += K.noexec[i] && !K.imported[i];
   }
   CHECK(exec >= 1 && data >= 3, "code in executable buffers only (%u code, %u data)", exec, data);

   CHECK(K.nr_subs == 2, "one pass: two SUBMITs (%u)", K.nr_subs);
   if (K.nr_subs == 2) {
      const struct k_submit *v = &K.sub[0], *f = &K.sub[1];
      CHECK(v->requirements == 0 && v->in_count == 0 && v->jc, "the vertex/tiler chain first, waiting on nothing");
      CHECK(f->requirements == PANFROST_JD_REQ_FS && f->jc, "then the fragment chain, as fragment work");
      CHECK(f->in_count == 1 && f->in0 == v->out && f->in_signalled, "the fragment chain waits on the first's sync");
      CHECK(v->bos_ok && f->bos_ok && v->bo_count > 3, "every live buffer in each list, once (%u)", v->bo_count);
   }
   CHECK(k_live_bos() == 0, "every buffer closed with the device (%u left)", k_live_bos());
   CHECK(K.fd > 0 && fcntl(K.fd, F_GETFD) == -1, "the descriptor closed with the device");
   unsigned syncs = 0;
   for (unsigned i = 0; i < K_MAX_SYNCS; i++)
      syncs += K.sync_live[i];
   CHECK(syncs == 0, "every sync object destroyed with the device (%u left)", syncs);
}

static void
test_failures(void)
{
   k_reset();
   K.no_device = true;
   CHECK(!mmd_device_open("panfrost", NULL) && strstr(mmd_last_error(), "no Panfrost device"),
         "no device: %s", mmd_last_error());

   k_reset();
   struct mm_gpu *g = mm_drm_gpu_open();
   CHECK(g && g->gpu_id == 0x62210010 && g->tiler_features == 0x809, "the G72's id and tiler features");
   if (!g)
      return;
   struct mm_bo bo;
   CHECK(g->ops->bo_new(g->impl, 4096, false, "t", &bo) && bo.cpu && bo.gpu, "a buffer");
   uint64_t seqno = 0;
   CHECK(g->ops->submit(g->impl, bo.gpu, 0, &seqno) && g->ops->wait(g->impl, seqno, 1000000) == 0,
         "a vertex-only submission completes");
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   const int64_t now = (int64_t)ts.tv_sec * 1000000000ll + ts.tv_nsec;
   CHECK(K.last_timeout >= now + 900000 && K.last_timeout <= now + 1000000, "a 1 ms wait: an absolute deadline 1 ms on (%lld)",
         (long long)(K.last_timeout - now));
   CHECK(g->ops->wait(g->impl, seqno, UINT64_MAX) == 0 && K.last_timeout == INT64_MAX, "no timeout: INT64_MAX");
   CHECK(g->ops->wait(g->impl, seqno + 1, 0) == -1, "a wait for a submission never made fails");
   /* Imported pages are cached and the Mali does not snoop: their lines are cleaned and invalidated around the GPU. */
   void *host = aligned_alloc(16384, 32768);
   struct mm_bo hb;
   struct mm_drm_stats st0, st1;
   mm_drm_gpu_stats(g, &st0);
   CHECK(host && g->ops->bo_import(g->impl, host, 32768, "host", &hb) && hb.imported, "a no-copy buffer");
   CHECK(g->ops->submit(g->impl, bo.gpu, 0, &seqno) && g->ops->wait(g->impl, seqno, 1000000) == 0, "a submission");
   mm_drm_gpu_stats(g, &st1);
   CHECK(st1.host_syncs - st0.host_syncs == 2 && st1.host_sync_bytes - st0.host_sync_bytes == 2 * 32768,
         "the imported pages synced before the submit and after the wait (%llu, %llu bytes)",
         (unsigned long long)(st1.host_syncs - st0.host_syncs), (unsigned long long)(st1.host_sync_bytes - st0.host_sync_bytes));
   CHECK(st1.submits - st0.submits == 1 && st1.waits - st0.waits == 1 && st1.last_submit_vtc == 0 && st1.last_wait == 0,
         "the submit and wait return values kept for mmtest --verbose");
   /* M2: the caller syncs a pass's ranges (sync_by_caller): submit and wait sync nothing, ops->sync only the part of
    * each import a range covers (here the second 16 KiB of the 32, and a range in no import). */
   g->sync_by_caller = true;
   mm_drm_gpu_stats(g, &st0);
   CHECK(g->ops->submit(g->impl, bo.gpu, 0, &seqno) && g->ops->wait(g->impl, seqno, 1000000) == 0, "a submission");
   const struct mm_range part[2] = {{.gpu = hb.gpu + 16384, .size = 65536, .written = true}, {.gpu = bo.gpu, .size = 64}};
   g->ops->sync(g->impl, part, 2);
   mm_drm_gpu_stats(g, &st1);
   CHECK(st1.host_syncs - st0.host_syncs == 1 && st1.host_sync_bytes - st0.host_sync_bytes == 16384,
         "synced by the caller: only the range's part of the import (%llu, %llu bytes)",
         (unsigned long long)(st1.host_syncs - st0.host_syncs), (unsigned long long)(st1.host_sync_bytes - st0.host_sync_bytes));
   g->ops->sync(g->impl, NULL, 0);
   mm_drm_gpu_stats(g, &st0);
   CHECK(st0.host_sync_bytes - st1.host_sync_bytes == 32768, "synced by the caller, every import: all of it");
   g->sync_by_caller = false;
   g->ops->bo_free(g->impl, &hb);
   free(host);
   K.fail_submit = true;
   CHECK(!g->ops->submit(g->impl, 0, bo.gpu, &seqno) && strstr(mm_last_error(), "SUBMIT of the fragment chain"),
         "a refused SUBMIT: %s", mm_last_error());
   K.fail_submit = false;
   void *odd = aligned_alloc(4096, 8192);
   struct mm_bo imp;
   CHECK(!g->ops->bo_import(g->impl, odd, 8192, "odd", &imp) && strstr(mm_last_error(), "IMPORT_HOST"),
         "memory not on 16 KiB pages refused by the kernel: %s", mm_last_error());
   free(odd);
   g->ops->bo_free(g->impl, &bo);
   mm_drm_gpu_close(g);
   CHECK(k_live_bos() == 0 && K.bad == 0, "closed cleanly");
   mm_fake_gpu_destroy(K.mem);
   K.mem = NULL;
}

/* A pass whose jobs the GPU did not finish fails its command buffer by name (the phone's first runs said "faults 0"). */
static void
test_unfinished_jobs(void)
{
   k_reset();
   NmbDevice *dev = mmd_device_open("panfrost", NULL);
   CHECK(dev != NULL, "a device: %s", mmd_last_error());
   if (!dev)
      return;
   NmbQueue *q = mmd_queue_new(dev);
   const uint32_t w = 64, h = 32, pitch = (uint32_t)mmd_device_linear_bytes_per_row(dev, 80, w);
   void *mem = aligned_alloc(16384, 16384);
   NmbBuffer *buf = mmd_buffer_new_no_copy(dev, mem, 16384, 0);
   struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = w, .height = h, .levels = 1, .samples = 1};
   NmbTexture *tex = buf ? mmd_texture_new_on_buffer(buf, &td, 0, pitch, true) : NULL;
   for (unsigned leave = 0; leave < 2 && tex; leave++) {
      K.leave_jobs = leave;
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      struct NmbRenderPassDescriptor pass = {.width = w, .height = h};
      pass.colors[0] = (struct NmbPassAttachment){.texture = tex, .load = 2, .store = 1, .clear = {0, 0, 0, 1}};
      NmbEncoder *enc = mmd_render_encoder_new(cb, &pass);
      CHECK(enc && mmd_encoder_end(enc) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0,
            "a clear committed");
      char err[160] = "";
      mmd_command_buffer_error(cb, err, sizeof(err));
      if (leave)
         CHECK(mmd_command_buffer_status(cb) == 5 && strstr(err, "did not complete"),
               "a job the GPU left unfinished fails the command buffer: %s", err);
      else
         CHECK(mmd_command_buffer_status(cb) == 4, "jobs the GPU marked done complete it (%s)", err);
      mmd_command_buffer_release(cb);
   }
   K.leave_jobs = false;
   mmd_texture_release(tex);
   mmd_buffer_release(buf);
   free(mem);
   mmd_queue_release(q);
   mmd_device_release(dev);
   CHECK(k_live_bos() == 0, "closed cleanly");
   mm_fake_gpu_destroy(K.mem);
   K.mem = NULL;
}

/* Twin of the backend's 1024-buffer limit: a session's live buffers and textures are more than that (each its own
 * buffer, and backboardd's layers are many); the list grows now. */
static void
test_many_buffers(void)
{
   k_reset();
   struct mm_gpu *g = mm_drm_gpu_open();
   CHECK(g, "the backend: %s", mmd_last_error());
   if (!g)
      return;
   enum { N = 1100 };
   struct mm_bo *bos = calloc(N, sizeof(*bos));
   unsigned made = 0;
   for (unsigned i = 0; i < N; i++)
      made += g->ops->bo_new(g->impl, 4096, false, "n9", &bos[i]);
   CHECK(made == N, "%u of %u live buffers (it stopped at 1024): %s", made, N, mmd_last_error());
   CHECK(k_live_bos() == made, "each one the kernel's (%u)", k_live_bos());
   for (unsigned i = 0; i < made; i++)
      g->ops->bo_free(g->impl, &bos[i]);
   CHECK(k_live_bos() == 0, "every one closed (%u left)", k_live_bos());
   free(bos);
   mm_drm_gpu_close(g);
   mm_fake_gpu_destroy(K.mem);
   K.mem = NULL;
}

void
mm_test_drm(void)
{
   test_frame_on_drm();
   test_many_buffers();
   test_failures();
   test_unfinished_jobs();
}
