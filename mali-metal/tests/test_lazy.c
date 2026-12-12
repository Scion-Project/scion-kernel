/* SPDX-License-Identifier: MIT */
/*
 * MM_LAZY_HEAP=1 (docs/ios27/METAL-MEMORY.md): what a Metal device costs a process that never draws.
 *
 * Every buffer the phone's kernel makes for a client is wired kernel memory, and until this switch a mali-metal device
 * made its 16 MiB tiler heap (and the sample positions) when it opened. Most processes that ask Metal for a device
 * never begin a render pass: a framework asks, makes a queue, perhaps a library and a texture, and leaves it there.
 * With the switch the pair is made by the device's first render pass, once, on whichever thread begins it.
 *
 * Held here, on the fake GPU (its count of live bytes is every byte the device has asked the GPU for):
 *   - the default is unchanged: the heap at device open;
 *   - with the switch, a device, a queue, libraries, functions, a compute pipeline, a compute pass run to completion
 *     and an empty command buffer hold no heap and no sample positions, and the open itself holds no GPU byte at all;
 *   - the first render pass makes exactly one heap of the size asked and one buffer of sample positions; later passes
 *     and passes begun on four threads at once make no other; its job chains decode clean;
 *   - a device closed without a pass, and one closed after, leave nothing live;
 *   - twins: the heap made at the open after all (mutation 1), and one made at every pass (mutation 2), both fail.
 */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "mm_test.h"
#include "mm_tri_air.h"
#include "mmd_abi.h"

struct mm_fake_gpu *mm_objects_fake_gpu(struct NmbDevice *d);
struct mm_device *mm_objects_mm_device(NmbDevice *d);

#define HEAP_BYTES (16ull << 20)

/* The live buffers of that name, and their bytes */
static unsigned
live_named(struct mm_fake_gpu *f, const char *name, uint64_t *bytes)
{
   unsigned n = 0;
   uint64_t b = 0;
   pthread_mutex_lock(&f->lock);
   for (unsigned i = 0; i < f->nr_bos; i++) {
      if (f->live[i] && f->bos[i].name && !strcmp(f->bos[i].name, name)) {
         n++;
         b += f->bos[i].size;
      }
   }
   pthread_mutex_unlock(&f->lock);
   if (bytes)
      *bytes = b;
   return n;
}

static uint64_t
live_bytes(struct mm_fake_gpu *f)
{
   pthread_mutex_lock(&f->lock);
   const uint64_t b = f->bytes_live;
   pthread_mutex_unlock(&f->lock);
   return b;
}

static void
lazy_switch(bool on)
{
   if (on)
      setenv("MM_LAZY_HEAP", "1", 1);
   else
      unsetenv("MM_LAZY_HEAP");
   mm_switches_reread();
}

static char lazy_line[256];

static void
lazy_log(const char *line)
{
   if (strstr(line, "tiler heap:"))
      snprintf(lazy_line, sizeof(lazy_line), "%s", line);
}

/* A device just opened holds nothing of the GPU's (the property the twin of mutation 1 breaks) */
static bool
open_is_empty(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return false;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   struct mm_heap_stats hs;
   mm_device_heap_stats(mm_objects_mm_device(dev), &hs);
   const bool empty = live_bytes(f) == 0 && !live_named(f, "mm-tiler-heap", NULL) &&
                      !live_named(f, "mm-sample-positions", NULL) && hs.bytes == 0 && hs.makes == 0;
   mmd_device_release(dev);
   return empty;
}

struct lazy_frame {
   NmbDevice *dev;
   NmbQueue *q;
   NmbRenderPipeline *rp;
   NmbBuffer *vbo;
   NmbTexture *target, *tex;
   NmbSampler *smp;
   bool draw, ok;
};

/* One render pass into f->target (a clear, and a draw when asked), committed and waited for */
static void *
lazy_pass(void *arg)
{
   struct lazy_frame *f = arg;
   NmbCommandBuffer *cb = mmd_command_buffer_new(f->q);
   struct NmbRenderPassDescriptor *pass = calloc(1, sizeof(*pass));
   pass->colors[0] = (struct NmbPassAttachment){.texture = f->target, .load = 2, .store = 1, .clear = {0, 0, 0, 1}};
   pass->width = 64;
   pass->height = 32;
   NmbEncoder *enc = cb ? mmd_render_encoder_new(cb, pass) : NULL;
   bool ok = enc != NULL;
   if (enc && f->draw) {
      const double vp[6] = {0, 0, 64, 32, 0, 1};
      ok = mmd_render_set_pipeline(enc, f->rp) && mmd_encoder_set_buffer(enc, 1, f->vbo, 0, 30) &&
           mmd_encoder_set_texture(enc, 2, f->tex, 0) && mmd_encoder_set_sampler(enc, 2, f->smp, 0) &&
           mmd_render_set_viewport(enc, vp) && mmd_render_draw(enc, 4, 0, 4, 1, 0);
   }
   ok = enc && mmd_encoder_end(enc) && ok;
   ok = cb && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 5000) == 0 &&
        mmd_command_buffer_status(cb) == 4 && ok;
   mmd_command_buffer_release(cb);
   free(pass);
   f->ok = ok;
   return NULL;
}

/* After `passes` render passes one after another on a lazy device: exactly one heap and one buffer of sample positions
 * (the property the twin of mutation 2 breaks) */
static bool
one_heap_after(unsigned passes)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return false;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = 64, .height = 32, .levels = 1, .samples = 1};
   struct lazy_frame fr = {.dev = dev, .q = mmd_queue_new(dev), .target = mmd_texture_new(dev, &td)};
   bool ok = fr.q && fr.target;
   for (unsigned i = 0; ok && i < passes; i++) {
      lazy_pass(&fr);
      ok = fr.ok;
   }
   uint64_t hb = 0;
   struct mm_heap_stats hs;
   mm_device_heap_stats(mm_objects_mm_device(dev), &hs);
   ok = ok && live_named(f, "mm-tiler-heap", &hb) == 1 && hb == HEAP_BYTES &&
        live_named(f, "mm-sample-positions", NULL) == 1 && hs.makes == 1 && hs.bytes == HEAP_BYTES;
   mmd_texture_release(fr.target);
   mmd_queue_release(fr.q);
   mmd_device_release(dev);
   return ok;
}

static void
test_default_is_eager(void)
{
   lazy_switch(false);
   NmbDevice *dev = mmd_device_open("fake", NULL);
   CHECK(dev, "device: %s", mmd_last_error());
   if (!dev)
      return;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   uint64_t hb = 0, pb = 0;
   struct mm_heap_stats hs;
   mm_device_heap_stats(mm_objects_mm_device(dev), &hs);
   CHECK(live_named(f, "mm-tiler-heap", &hb) == 1 && hb == HEAP_BYTES && live_named(f, "mm-sample-positions", &pb) == 1 &&
            live_bytes(f) == hb + pb,
         "without the switch the device opens with its heap, as before (%llu bytes live)",
         (unsigned long long)live_bytes(f));
   CHECK(!hs.lazy && hs.makes == 1 && hs.bytes == HEAP_BYTES && hs.positions_bytes == pb, "its statistics say so");
   mmd_device_release(dev);
}

static void
test_lazy_device(void)
{
   lazy_switch(true);
   CHECK(open_is_empty(), "MM_LAZY_HEAP=1: a device just opened holds no GPU memory");

   NmbDevice *dev = mmd_device_open("fake", NULL);
   CHECK(dev, "device: %s", mmd_last_error());
   if (!dev)
      return;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   struct mm_device *md = mm_objects_mm_device(dev);
   struct mm_heap_stats hs;

   /* what a framework that only asks does: a queue, libraries, functions, an empty command buffer */
   NmbQueue *q = mmd_queue_new(dev);
   NmbLibrary *vl = mmd_library_new(dev, mm_tri_vs_bc, mm_tri_vs_bc_size, true);
   NmbLibrary *fl = mmd_library_new(dev, mm_tri_fs_bc, mm_tri_fs_bc_size, true);
   NmbFunction *vs = vl ? mmd_function_new(vl, "mm_tri_vs") : NULL;
   NmbFunction *fs = fl ? mmd_function_new(fl, "mm_tri_fs") : NULL;
   CHECK(q && vs && fs, "queue, libraries, functions: %s", mmd_last_error());
   NmbCommandBuffer *empty = q ? mmd_command_buffer_new(q) : NULL;
   CHECK(empty && mmd_command_buffer_commit(empty) && mmd_command_buffer_wait(empty, 5000) == 0,
         "an empty command buffer completes: %s", mmd_last_error());
   mmd_command_buffer_release(empty);
   CHECK(live_bytes(f) == 0, "a queue, two libraries, their functions and an empty command buffer: still no GPU memory "
         "(%llu bytes)", (unsigned long long)live_bytes(f));

   /* objects that do take memory take their own, never the heap: a pipeline, a texture, a buffer, a compute pass */
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = 80, .write_mask = 0xf};
   rpd->vertex_inputs = 1;
   rpd->attributes[0] = (struct NmbVertexAttribute){29, 0, 30};
   rpd->attributes[1] = (struct NmbVertexAttribute){29, 8, 30};
   rpd->layouts[30] = (struct NmbVertexLayout){16, 1, 1};
   NmbRenderPipeline *rp = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
   free(rpd);
   CHECK(rp, "pipeline: %s", mmd_last_error());
   struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = 64, .height = 32, .levels = 1, .samples = 1};
   NmbTexture *target = mmd_texture_new(dev, &td);
   const float v[] = {-1, -1, 0, 1, 1, -1, 1, 1, -1, 1, 0, 0, 1, 1, 1, 0};
   NmbBuffer *vbo = mmd_buffer_new(dev, sizeof(v), 0, v);
   struct NmbTextureDescriptor tt = {.type = 2, .format = 70, .width = 8, .height = 8, .levels = 1, .samples = 1};
   NmbTexture *tex = mmd_texture_new(dev, &tt);
   struct NmbSamplerDescriptor sd = {.min_filter = 1, .mag_filter = 1, .normalized = 1, .lod_max = 1000};
   NmbSampler *smp = mmd_sampler_new(dev, &sd);
   NmbLibrary *cl = mmd_library_new(dev, mm_tg_cs_bc, mm_tg_cs_bc_size, true);
   NmbFunction *cf = cl ? mmd_function_new(cl, "mm_tg_cs") : NULL;
   NmbComputePipeline *cp = cf ? mmd_compute_pipeline_new(dev, cf) : NULL;
   NmbBuffer *out = mmd_buffer_new(dev, 4096, 0, NULL), *info = mmd_buffer_new(dev, 64, 0, NULL);
   NmbCommandBuffer *ccb = q ? mmd_command_buffer_new(q) : NULL;
   NmbEncoder *ce = ccb ? mmd_compute_encoder_new(ccb) : NULL;
   const uint32_t c = 7;
   const uint64_t g4[3] = {4, 1, 1}, l16[3] = {16, 1, 1};
   CHECK(cp && ce && mmd_compute_set_pipeline(ce, cp) && mmd_encoder_set_buffer(ce, 0, out, 0, 0) &&
            mmd_encoder_set_bytes(ce, 0, &c, 4, 1) && mmd_encoder_set_buffer(ce, 0, info, 0, 2) &&
            mmd_compute_set_threadgroup_memory(ce, 2048, 0) && mmd_compute_dispatch(ce, g4, l16, false) &&
            mmd_encoder_end(ce) && mmd_command_buffer_commit(ccb) && mmd_command_buffer_wait(ccb, 5000) == 0 &&
            mmd_command_buffer_status(ccb) == 4,
         "a compute pass, completed: %s", mmd_last_error());
   mmd_command_buffer_release(ccb);
   mm_device_heap_stats(md, &hs);
   CHECK(target && vbo && tex && smp && live_bytes(f) > 0 && !live_named(f, "mm-tiler-heap", NULL) &&
            !live_named(f, "mm-sample-positions", NULL) && hs.lazy && hs.makes == 0 && hs.bytes == 0,
         "a pipeline, textures, a sampler, buffers and a completed compute pass: no tiler heap, no sample positions (%llu bytes "
         "live, %u heaps made)", (unsigned long long)live_bytes(f), hs.makes);
   CHECK(live_bytes(f) < (1u << 20), "all of it under 1 MiB (%llu bytes)", (unsigned long long)live_bytes(f));

   /* the first render pass makes the pair, once, and says so; its chains decode */
   const uint64_t before = live_bytes(f);
   lazy_line[0] = 0;
   mm_set_log_hook(lazy_log);
   struct lazy_frame fr = {.dev = dev, .q = q, .rp = rp, .vbo = vbo, .target = target, .tex = tex, .smp = smp,
                           .draw = true};
   const unsigned submits0 = f->nr_submits;
   lazy_pass(&fr);
   mm_set_log_hook(NULL);
   uint64_t hb = 0, pb = 0;
   mm_device_heap_stats(md, &hs);
   CHECK(fr.ok, "the first render pass, a draw, completed: %s", mmd_last_error());
   CHECK(live_named(f, "mm-tiler-heap", &hb) == 1 && hb == HEAP_BYTES && live_named(f, "mm-sample-positions", &pb) == 1 &&
            hs.makes == 1 && hs.bytes == HEAP_BYTES && hs.positions_bytes == pb && live_bytes(f) >= before + hb + pb,
         "it made one heap of 16 MiB and the sample positions (%u heaps, %llu bytes)", hs.makes, (unsigned long long)hb);
   CHECK(strstr(lazy_line, "16 MiB made at the first render pass (MM_LAZY_HEAP=1)"), "and said so: %s", lazy_line);
   CHECK(f->nr_submits == submits0 + 1, "one submission");
   if (f->nr_submits == submits0 + 1) {
      const struct mm_fake_submit s = f->submits[(f->nr_submits - 1) % MM_FAKE_MAX_SUBMITS];
      char *text = NULL;
      CHECK(s.vtc_jc && mm_test_decode(f, s.vtc_jc, &text), "pandecode of its vertex/tiler chain:\n%s", text);
      free(text);
      text = NULL;
      CHECK(s.frag_jc && mm_test_decode(f, s.frag_jc, &text), "pandecode of its fragment chain:\n%s", text);
      free(text);
   }

   /* later passes, one after another and four threads at once, make no other */
   lazy_line[0] = 0;
   mm_set_log_hook(lazy_log);
   for (unsigned i = 0; i < 3; i++) {
      fr.draw = i & 1;
      lazy_pass(&fr);
      CHECK(fr.ok, "pass %u after the first: %s", i, mmd_last_error());
   }
   mm_set_log_hook(NULL);
   mm_device_heap_stats(md, &hs);
   CHECK(live_named(f, "mm-tiler-heap", NULL) == 1 && live_named(f, "mm-sample-positions", NULL) == 1 && hs.makes == 1 &&
            !lazy_line[0],
         "three more passes: the same heap, no second line (%u made; %s)", hs.makes, lazy_line);

   mmd_render_pipeline_release(rp);
   mmd_compute_pipeline_release(cp);
   mmd_function_release(cf);
   mmd_library_release(cl);
   mmd_buffer_release(out);
   mmd_buffer_release(info);
   mmd_buffer_release(vbo);
   mmd_texture_release(target);
   mmd_texture_release(tex);
   mmd_sampler_release(smp);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_library_release(vl);
   mmd_library_release(fl);
   mmd_queue_release(q);
   mmd_device_release(dev);
}

#define LAZY_THREADS 4

/* Four threads begin their device's first render passes at once: one heap */
static void
test_lazy_threads(void)
{
   lazy_switch(true);
   for (unsigned round = 0; round < 8; round++) {
      NmbDevice *dev = mmd_device_open("fake", NULL);
      if (!dev)
         return;
      struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
      NmbQueue *q = mmd_queue_new(dev);
      struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = 64, .height = 32, .levels = 1, .samples = 1};
      struct lazy_frame fr[LAZY_THREADS];
      pthread_t th[LAZY_THREADS];
      for (unsigned i = 0; i < LAZY_THREADS; i++)
         fr[i] = (struct lazy_frame){.dev = dev, .q = q, .target = mmd_texture_new(dev, &td)};
      CHECK(!live_named(f, "mm-tiler-heap", NULL), "no heap before the threads start");
      unsigned started = 0;
      for (unsigned i = 0; i < LAZY_THREADS; i++)
         started += pthread_create(&th[i], NULL, lazy_pass, &fr[i]) == 0;
      unsigned ok = 0;
      for (unsigned i = 0; i < started; i++) {
         pthread_join(th[i], NULL);
         ok += fr[i].ok;
      }
      struct mm_heap_stats hs;
      uint64_t hb = 0;
      mm_device_heap_stats(mm_objects_mm_device(dev), &hs);
      CHECK(started == LAZY_THREADS && ok == LAZY_THREADS && live_named(f, "mm-tiler-heap", &hb) == 1 && hb == HEAP_BYTES &&
               live_named(f, "mm-sample-positions", NULL) == 1 && hs.makes == 1,
            "round %u: %u of %u passes begun at once completed over one heap (%u made, %llu bytes)", round, ok,
            LAZY_THREADS, hs.makes, (unsigned long long)hb);
      for (unsigned i = 0; i < LAZY_THREADS; i++)
         mmd_texture_release(fr[i].target);
      mmd_queue_release(q);
      mmd_device_release(dev);
   }
}

/* The device below the ABI: closed without a pass, and closed after its heap was made, nothing stays live */
static void
test_lazy_close(void)
{
   lazy_switch(true);
   struct mm_fake_gpu *f = mm_fake_gpu_new();
   struct mm_device *dev = f ? mm_device_new(&f->gpu) : NULL;
   CHECK(dev && live_bytes(f) == 0, "a lazy device below the ABI holds nothing");
   mm_device_destroy(dev);
   CHECK(f && live_bytes(f) == 0, "closed without a pass: nothing live");
   dev = f ? mm_device_new(&f->gpu) : NULL;
   CHECK(dev && mm_device_heap_ensure(dev) && mm_device_heap_ensure(dev) && live_named(f, "mm-tiler-heap", NULL) == 1 &&
            live_bytes(f) > HEAP_BYTES,
         "the heap asked for twice is made once (%llu bytes)", f ? (unsigned long long)live_bytes(f) : 0);
   mm_device_destroy(dev);
   CHECK(f && live_bytes(f) == 0, "closed after: the heap and the sample positions went with it (%llu bytes live)",
         f ? (unsigned long long)live_bytes(f) : 0);
   mm_fake_gpu_destroy(f);
}

static void
test_lazy_twins(void)
{
   lazy_switch(true);
   CHECK(one_heap_after(3), "three passes on a lazy device: one heap");
   mm_lazy_heap_mutation = 1; /* the heap at the open after all */
   CHECK(!open_is_empty(), "twin: with the heap made at the open, a device just opened is not empty");
   mm_lazy_heap_mutation = 2; /* a heap at every pass */
   CHECK(!one_heap_after(3), "twin: with a heap made at every pass, three passes do not leave one");
   mm_lazy_heap_mutation = 0;
   CHECK(open_is_empty() && one_heap_after(3), "and without the twins both hold again");
}

void
mm_test_lazy(void)
{
   test_default_is_eager();
   test_lazy_device();
   test_lazy_threads();
   test_lazy_close();
   test_lazy_twins();
   lazy_switch(false); /* the tests after this one: the default */
}
