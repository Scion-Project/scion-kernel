/* SPDX-License-Identifier: MIT */
/*
 * The GPU on the phone (M1): mm_gpu_ops over Panfrost's DRM requests, as starbite-drm carries them to the kernel's
 * StarbiteMali (tools/ios27/mesa-ios/starbite-drm: drmOpenWithType, drmIoctl, the sync objects, IMPORT_HOST). The
 * same requests and structures as PanVK's, so the kernel sees nothing new:
 *
 *   bo_new     CREATE_BO (PANFROST_BO_NOEXEC unless the buffer holds code), MMAP_BO; on iOS the "mmap offset" is the
 *              address the kernel mapped the buffer at (starbite-drm's convention), elsewhere it is mmap()'d
 *   bo_import  starbite_drm_import_host (16 KiB aligned whole pages: an IOSurface's, newBufferWithBytesNoCopy:'s)
 *   bo_free    munmap where we mapped, GEM_CLOSE
 *   submit     the vertex/tiler chain, then the fragment chain (PANFROST_JD_REQ_FS) waiting on the first's sync object,
 *              each with every live buffer in its list (M1; M2 lists the pass's own)
 *   wait       the fragment chain's sync object (StarbiteMali completes a chain inside SUBMIT today, so this returns at
 *              once; with an asynchronous kernel it is the real wait)
 *
 * The host tests link this file against a stand-in kernel (tests/test_drm.c) instead of starbite-drm.
 */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "drm-uapi/panfrost_drm.h"
#include "mali_metal.h"
#include "xf86drm.h"

#if defined(__APPLE__) && !defined(MM_DRM_MMAP_IS_ADDRESS)
#define MM_DRM_MMAP_IS_ADDRESS 1
#endif

#define MM_DRM_MAX_BOS     1024
#define MM_DRM_MAX_INFLIGHT 64

struct mm_drm_bo {
   uint32_t handle;
   uint64_t gpu;
   void *cpu;
   uint64_t size;
   bool mapped; /* mmap()'d by us (not iOS, not an import) */
};

struct mm_drm_gpu {
   struct mm_gpu gpu;
   int fd;
   struct mm_drm_bo bos[MM_DRM_MAX_BOS];
   unsigned nr_bos;
   uint32_t syncobj[MM_DRM_MAX_INFLIGHT]; /* per submission, the fragment chain's */
   uint64_t seqno;
   /* The buffer list and the sync objects: buffers come and go on the encoding threads while the completion
    * threads submit. */
   pthread_mutex_t lock;
};

static bool
drm_param(struct mm_drm_gpu *g, uint32_t param, uint64_t *value)
{
   struct drm_panfrost_get_param p = {.param = param};
   if (drmIoctl(g->fd, DRM_IOCTL_PANFROST_GET_PARAM, &p)) {
      mm_set_error("mali-metal: GET_PARAM %u: %s", param, strerror(errno));
      return false;
   }
   *value = p.value;
   return true;
}

static bool
drm_track(struct mm_drm_gpu *g, const struct mm_drm_bo *bo)
{
   if (g->nr_bos == MM_DRM_MAX_BOS) {
      mm_set_error("mali-metal: more than %u buffers", MM_DRM_MAX_BOS);
      return false;
   }
   g->bos[g->nr_bos++] = *bo;
   return true;
}

static void
drm_close(struct mm_drm_gpu *g, struct mm_drm_bo *bo)
{
#if !MM_DRM_MMAP_IS_ADDRESS
   if (bo->mapped && bo->cpu)
      munmap(bo->cpu, bo->size);
#endif
   drmCloseBufferHandle(g->fd, bo->handle);
}

static bool
drm_bo_new(void *impl, uint64_t size, bool exec, const char *name, struct mm_bo *out)
{
   struct mm_drm_gpu *g = impl;
   (void)name;
   if (size == 0 || size > UINT32_MAX) {
      mm_set_error("mali-metal: a buffer of %llu bytes", (unsigned long long)size);
      return false;
   }
   struct drm_panfrost_create_bo c = {.size = (uint32_t)size, .flags = exec ? 0 : PANFROST_BO_NOEXEC};
   if (drmIoctl(g->fd, DRM_IOCTL_PANFROST_CREATE_BO, &c)) {
      mm_set_error("mali-metal: CREATE_BO of %llu bytes: %s", (unsigned long long)size, strerror(errno));
      return false;
   }
   struct mm_drm_bo bo = {.handle = c.handle, .gpu = c.offset, .size = size};
   struct drm_panfrost_mmap_bo m = {.handle = c.handle};
   if (drmIoctl(g->fd, DRM_IOCTL_PANFROST_MMAP_BO, &m)) {
      mm_set_error("mali-metal: MMAP_BO: %s", strerror(errno));
      drm_close(g, &bo);
      return false;
   }
#if MM_DRM_MMAP_IS_ADDRESS
   bo.cpu = (void *)(uintptr_t)m.offset;
#else
   bo.cpu = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, g->fd, (off_t)m.offset);
   if (bo.cpu == MAP_FAILED) {
      mm_set_error("mali-metal: mmap of a buffer: %s", strerror(errno));
      bo.cpu = NULL;
      drm_close(g, &bo);
      return false;
   }
   bo.mapped = true;
#endif
   pthread_mutex_lock(&g->lock);
   const bool tracked = bo.cpu && drm_track(g, &bo);
   pthread_mutex_unlock(&g->lock);
   if (!tracked) {
      drm_close(g, &bo);
      return false;
   }
   *out = (struct mm_bo){.cpu = bo.cpu, .gpu = bo.gpu, .size = size, .exec = exec, .name = name};
   return true;
}

static bool
drm_bo_import(void *impl, void *cpu, uint64_t size, const char *name, struct mm_bo *out)
{
   struct mm_drm_gpu *g = impl;
   struct mm_drm_bo bo = {.cpu = cpu, .size = size};
   if (starbite_drm_import_host(g->fd, cpu, size, &bo.handle)) {
      mm_set_error("mali-metal: IMPORT_HOST of %llu bytes at %p: %s", (unsigned long long)size, cpu, strerror(errno));
      return false;
   }
   struct drm_panfrost_get_bo_offset o = {.handle = bo.handle};
   if (drmIoctl(g->fd, DRM_IOCTL_PANFROST_GET_BO_OFFSET, &o)) {
      mm_set_error("mali-metal: GET_BO_OFFSET: %s", strerror(errno));
      drm_close(g, &bo);
      return false;
   }
   bo.gpu = o.offset;
   pthread_mutex_lock(&g->lock);
   const bool tracked = drm_track(g, &bo);
   pthread_mutex_unlock(&g->lock);
   if (!tracked) {
      drm_close(g, &bo);
      return false;
   }
   *out = (struct mm_bo){.cpu = cpu, .gpu = bo.gpu, .size = size, .imported = true, .name = name};
   return true;
}

static void
drm_bo_free(void *impl, struct mm_bo *bo)
{
   struct mm_drm_gpu *g = impl;
   pthread_mutex_lock(&g->lock);
   for (unsigned i = 0; i < g->nr_bos; i++) {
      if (g->bos[i].gpu == bo->gpu) {
         struct mm_drm_bo gone = g->bos[i];
         g->bos[i] = g->bos[--g->nr_bos];
         pthread_mutex_unlock(&g->lock);
         drm_close(g, &gone);
         memset(bo, 0, sizeof(*bo));
         return;
      }
   }
   pthread_mutex_unlock(&g->lock);
}

static bool
drm_submit(void *impl, uint64_t vtc_jc, uint64_t frag_jc, uint64_t *seqno)
{
   struct mm_drm_gpu *g = impl;
   pthread_mutex_lock(&g->lock); /* one submission at a time, in seqno order */
   uint32_t *handles = malloc(sizeof(uint32_t) * (g->nr_bos ? g->nr_bos : 1));
   uint32_t vtc_done = 0, frag_done = 0;
   bool ok = false;
   if (!handles) {
      pthread_mutex_unlock(&g->lock);
      mm_set_error("mali-metal: out of memory");
      return false;
   }
   for (unsigned i = 0; i < g->nr_bos; i++)
      handles[i] = g->bos[i].handle;
   if (drmSyncobjCreate(g->fd, 0, &vtc_done) || drmSyncobjCreate(g->fd, 0, &frag_done)) {
      mm_set_error("mali-metal: no sync object: %s", strerror(errno));
      goto out;
   }
   if (vtc_jc) {
      struct drm_panfrost_submit s = {
         .jc = vtc_jc,
         .out_sync = vtc_done,
         .bo_handles = (uintptr_t)handles,
         .bo_handle_count = g->nr_bos,
      };
      if (drmIoctl(g->fd, DRM_IOCTL_PANFROST_SUBMIT, &s)) {
         mm_set_error("mali-metal: SUBMIT of the vertex/tiler chain: %s", strerror(errno));
         goto out;
      }
   }
   if (frag_jc) {
      struct drm_panfrost_submit s = {
         .jc = frag_jc,
         .in_syncs = vtc_jc ? (uintptr_t)&vtc_done : 0,
         .in_sync_count = vtc_jc ? 1 : 0,
         .out_sync = frag_done,
         .bo_handles = (uintptr_t)handles,
         .bo_handle_count = g->nr_bos,
         .requirements = PANFROST_JD_REQ_FS,
      };
      if (drmIoctl(g->fd, DRM_IOCTL_PANFROST_SUBMIT, &s)) {
         mm_set_error("mali-metal: SUBMIT of the fragment chain: %s", strerror(errno));
         goto out;
      }
   }
   /* The seqno's sync object is the last chain's. */
   const uint64_t n = ++g->seqno;
   uint32_t *slot = &g->syncobj[n % MM_DRM_MAX_INFLIGHT];
   if (*slot)
      drmSyncobjDestroy(g->fd, *slot); /* a submission 64 back: waited for or never to be */
   *slot = frag_jc ? frag_done : vtc_done;
   if (frag_jc)
      frag_done = 0;
   else
      vtc_done = 0;
   *seqno = n;
   ok = true;
out:
   if (vtc_done)
      drmSyncobjDestroy(g->fd, vtc_done);
   if (frag_done)
      drmSyncobjDestroy(g->fd, frag_done);
   free(handles);
   pthread_mutex_unlock(&g->lock);
   return ok;
}

static int
drm_wait(void *impl, uint64_t seqno, uint64_t timeout_ns)
{
   struct mm_drm_gpu *g = impl;
   pthread_mutex_lock(&g->lock);
   const uint64_t last = g->seqno;
   uint32_t h = g->syncobj[seqno % MM_DRM_MAX_INFLIGHT];
   pthread_mutex_unlock(&g->lock);
   if (seqno == 0 || seqno > last) {
      mm_set_error("mali-metal: no submission %llu", (unsigned long long)seqno);
      return -1;
   }
   if (last - seqno >= MM_DRM_MAX_INFLIGHT / 2)
      return 0; /* its sync object may be reused already: it was waited for (or the chain is long done) */
   const int64_t t = timeout_ns > INT64_MAX ? INT64_MAX : (int64_t)timeout_ns;
   if (drmSyncobjWait(g->fd, &h, 1, t, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT, NULL)) {
      if (errno == ETIME || errno == ETIMEDOUT)
         return 1;
      mm_set_error("mali-metal: waiting for submission %llu: %s", (unsigned long long)seqno, strerror(errno));
      return -1;
   }
   return 0;
}

static const struct mm_gpu_ops drm_ops = {
   .bo_new = drm_bo_new,
   .bo_import = drm_bo_import,
   .bo_free = drm_bo_free,
   .submit = drm_submit,
   .wait = drm_wait,
};

struct mm_gpu *
mm_drm_gpu_open(void)
{
   struct mm_drm_gpu *g = calloc(1, sizeof(*g));
   if (!g) {
      mm_set_error("mali-metal: out of memory");
      return NULL;
   }
   pthread_mutex_init(&g->lock, NULL);
   g->fd = drmOpenWithType("panfrost", NULL, DRM_NODE_RENDER);
   if (g->fd < 0) {
      mm_set_error("mali-metal: no Panfrost device (starbite-drm): %s", strerror(errno));
      pthread_mutex_destroy(&g->lock);
      free(g);
      return NULL;
   }
   uint64_t prod = 0, rev = 0, tiler = 0;
   if (!drm_param(g, DRM_PANFROST_PARAM_GPU_PROD_ID, &prod) || !drm_param(g, DRM_PANFROST_PARAM_GPU_REVISION, &rev) ||
       !drm_param(g, DRM_PANFROST_PARAM_TILER_FEATURES, &tiler)) {
      close(g->fd);
      pthread_mutex_destroy(&g->lock);
      free(g);
      return NULL;
   }
   g->gpu = (struct mm_gpu){
      .ops = &drm_ops,
      .impl = g,
      .gpu_id = (prod << 16) | (rev & 0xffff),
      .tiler_features = (uint32_t)tiler,
   };
   return &g->gpu;
}

void
mm_drm_gpu_close(struct mm_gpu *gpu)
{
   if (!gpu)
      return;
   struct mm_drm_gpu *g = gpu->impl;
   for (unsigned i = 0; i < MM_DRM_MAX_INFLIGHT; i++) {
      if (g->syncobj[i])
         drmSyncobjDestroy(g->fd, g->syncobj[i]);
   }
   while (g->nr_bos)
      drm_close(g, &g->bos[--g->nr_bos]);
   close(g->fd); /* starbite-drm's descriptor is /dev/null's; the connection stays the process's */
   pthread_mutex_destroy(&g->lock);
   free(g);
}
