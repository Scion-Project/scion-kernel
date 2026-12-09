/* SPDX-License-Identifier: MIT */
/*
 * The Metal ABI end to end on the fake GPU, as the frontend calls it: device, buffer, texture upload, sampler,
 * library, pipeline (with a vertex buffer at Metal index 30, as Metal code often has it), queue, command buffer,
 * render encoder, draw, commit, completion on another thread; the submission decoded by pandecode. Then the
 * refusals the per-process fallback depends on, and the generated table that holds the whole ABI.
 */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "mm_test.h"
#include "mmd_abi.h"

struct done {
   pthread_t thread;
   int calls;
};

static void
on_done(void *ctx)
{
   struct done *d = ctx;
   d->thread = pthread_self();
   d->calls++;
}

/* The frame, on a backend: "fake" (memory: the device's fake GPU) or the phone's panfrost backend over the stand-in
 * kernel of tests/test_drm.c (memory: the kernel's). */
void
mm_test_frame(const char *loader, struct mm_fake_gpu *(*memory)(NmbDevice *))
{
   NmbDevice *dev = mmd_device_open(loader, NULL);
   CHECK(dev, "device: %s", mmd_last_error());
   if (!dev)
      return;
   char name[64];
   CHECK(mmd_device_name(dev, name, sizeof(name)) && strstr(name, "G72"), "name %s", name);
   CHECK(mmd_device_linear_bytes_per_row(dev, 80, 100) == 448, "linear row of 100 BGRA8 pixels");

   const float v[] = {-1, -1, 0, 1, 1, -1, 1, 1, -1, 1, 0, 0, 1, 1, 1, 0};
   NmbBuffer *vbo = mmd_buffer_new(dev, sizeof(v), 0, v);
   CHECK(vbo && memcmp(mmd_buffer_contents(vbo), v, sizeof(v)) == 0 && mmd_buffer_gpu_address(vbo) &&
            mmd_buffer_length(vbo) == sizeof(v),
         "vertex buffer: %s", mmd_last_error());

   /* The render target over caller memory, as an IOSurface arrives: a no-copy buffer and a texture on it. */
   void *surface;
   CHECK(posix_memalign(&surface, 16384, 256 * 4 * 128) == 0, "surface memory");
   NmbBuffer *sbuf = mmd_buffer_new_no_copy(dev, surface, 256 * 4 * 128, 0);
   struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = 256, .height = 128, .levels = 1, .samples = 1};
   NmbTexture *target = sbuf ? mmd_texture_new_on_buffer(sbuf, &td, 0, 1024, true) : NULL;
   CHECK(target, "target on a no-copy buffer: %s", mmd_last_error());

   struct NmbTextureDescriptor tt = {.type = 2, .format = 70, .width = 64, .height = 64, .levels = 1, .samples = 1};
   NmbTexture *tex = mmd_texture_new(dev, &tt);
   CHECK(tex, "texture: %s", mmd_last_error());
   uint32_t *px = malloc(64 * 64 * 4), *back = calloc(64 * 64, 4);
   for (unsigned i = 0; i < 64 * 64; i++)
      px[i] = 0xff000000u | (i * 2654435761u >> 8);
   const uint64_t region[6] = {0, 0, 0, 64, 64, 1};
   CHECK(tex && mmd_texture_replace(tex, region, 0, 0, px, 256, 0, 64 * 64 * 4), "replace: %s", mmd_last_error());
   CHECK(tex && mmd_texture_get_bytes(tex, back, 256, 0, 64 * 64 * 4, region, 0, 0) &&
            memcmp(px, back, 64 * 64 * 4) == 0,
         "texture bytes round trip");
   struct NmbTextureDescriptor got;
   if (tex) {
      mmd_texture_describe(tex, &got);
      CHECK(got.width == 64 && got.height == 64 && got.format == 70, "describe");
   }
   const uint64_t outside[6] = {60, 0, 0, 8, 1, 1};
   CHECK(tex && !mmd_texture_replace(tex, outside, 0, 0, px, 256, 0, 64 * 64 * 4), "a region past the edge refused");

   struct NmbSamplerDescriptor sd = {.min_filter = 1, .mag_filter = 1, .normalized = 1, .lod_max = 1000};
   NmbSampler *smp = mmd_sampler_new(dev, &sd);
   CHECK(smp, "sampler: %s", mmd_last_error());

   NmbLibrary *lib = mmd_library_new(dev, MM_BUILTIN_LIBRARY, strlen(MM_BUILTIN_LIBRARY), false);
   CHECK(lib && mmd_library_function_count(lib) == 3, "built-in library: %s", mmd_last_error());
   NmbFunction *vs = lib ? mmd_function_new(lib, "mm_vs_pos_uv") : NULL;
   NmbFunction *fs = lib ? mmd_function_new(lib, "mm_fs_textured") : NULL;
   CHECK(vs && fs && mmd_function_type(vs) == 1 && mmd_function_type(fs) == 2, "functions");
   CHECK(lib && !mmd_function_new(lib, "main0"), "an unknown function refused");

   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = 80, .write_mask = 0xf};
   rpd->vertex_inputs = 1;
   rpd->attributes[0] = (struct NmbVertexAttribute){29, 0, 30};
   rpd->attributes[1] = (struct NmbVertexAttribute){29, 8, 30};
   rpd->layouts[30] = (struct NmbVertexLayout){16, 1, 1};
   NmbRenderPipeline *rp = mmd_render_pipeline_new(dev, rpd);
   CHECK(rp, "pipeline: %s", mmd_last_error());
   rpd->colors[0].blending = 1;
   CHECK(!mmd_render_pipeline_new(dev, rpd) && strstr(mmd_last_error(), "not supported"), "blending refused (M2)");
   rpd->colors[0].blending = 0;

   NmbQueue *q = mmd_queue_new(dev);
   NmbCommandBuffer *cb = mmd_command_buffer_new(q);
   struct NmbRenderPassDescriptor *pass = calloc(1, sizeof(*pass));
   pass->colors[0] = (struct NmbPassAttachment){.texture = target, .load = 2, .store = 1, .clear = {0, 0, 0, 1}};
   pass->width = 256;
   pass->height = 128;
   NmbEncoder *enc = mmd_render_encoder_new(cb, pass);
   CHECK(enc, "encoder: %s", mmd_last_error());
   if (enc) {
      const double vp[6] = {0, 0, 256, 128, 0, 1};
      CHECK(mmd_render_set_pipeline(enc, rp), "set pipeline");
      CHECK(mmd_encoder_set_buffer(enc, 1, vbo, 0, 30), "set vertex buffer 30");
      CHECK(mmd_encoder_set_texture(enc, 2, tex, 0), "set texture");
      CHECK(mmd_encoder_set_sampler(enc, 2, smp, 0), "set sampler");
      CHECK(mmd_render_set_viewport(enc, vp), "viewport");
      CHECK(!mmd_render_draw(enc, 4, 0, 4, 2, 0), "instanced draws refused");
      CHECK(!mmd_encoder_set_buffer(enc, 2, vbo, 0, 0), "fragment buffers refused (M0.5)");
      CHECK(mmd_render_draw(enc, 4, 0, 4, 1, 0), "draw: %s", mmd_last_error());
      CHECK(mmd_encoder_end(enc), "end: %s", mmd_last_error());
   }
   struct done done = {0};
   CHECK(mmd_command_buffer_on_completed(cb, on_done, &done), "handler");
   CHECK(mmd_command_buffer_commit(cb), "commit: %s", mmd_last_error());
   CHECK(!mmd_command_buffer_commit(cb), "a second commit refused");
   CHECK(mmd_command_buffer_wait(cb, 1000) == 0 && mmd_command_buffer_status(cb) == 4, "completed (status %llu)",
         (unsigned long long)mmd_command_buffer_status(cb));
   struct mm_fake_gpu *f = memory(dev);
   CHECK(f && f->nr_submits == 1 && f->submits[0].vtc_jc && f->submits[0].frag_jc, "one submission of both chains");
   char *text = NULL;
   if (f && f->nr_submits == 1) {
      CHECK(mm_test_decode(f, f->submits[0].vtc_jc, &text), "pandecode of the frame's vertex/tiler chain:\n%s", text);
      free(text);
      CHECK(mm_test_decode(f, f->submits[0].frag_jc, &text), "pandecode of the frame's fragment chain:\n%s", text);
      free(text);
   }

   /* The passes' descriptors live as long as the command buffer: decoded first, then it goes. */
   mmd_command_buffer_release(cb); /* joins the completion thread */
   CHECK(done.calls == 1 && !pthread_equal(done.thread, pthread_self()), "the handler ran once, on another thread");

   /* The refusals the fallback relies on: each NULL/false with a reason that says so. */
   NmbCommandBuffer *cb2 = mmd_command_buffer_new(q);
   pass->colors[0].load = 1;
   CHECK(!mmd_render_encoder_new(cb2, pass) && strstr(mmd_last_error(), "MTLLoadActionLoad"), "load refused: %s",
         mmd_last_error());
   CHECK(!mmd_compute_encoder_new(cb2) && strcmp(mmd_last_error(), "mali-metal: not supported: nmb_compute_encoder_new") == 0,
         "compute refused: %s", mmd_last_error());
   CHECK(!mmd_library_new(dev, "MTLB", 4, false) && strstr(mmd_last_error(), "M0.5"), "metallibs refused (M0.5)");
   CHECK(mmd_command_buffer_uses_buffer(cb2, vbo) == -1, "an unknown dependency is -1 (the caller waits)");
   mmd_command_buffer_release(cb2);
   CHECK(!mmd_device_open("libvulkan.so", NULL) && strstr(mmd_last_error(), "not supported"), "an unknown backend");

   free(pass);
   free(rpd);
   free(px);
   free(back);
   mmd_queue_release(q);
   mmd_render_pipeline_release(rp);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_library_release(lib);
   mmd_sampler_release(smp);
   mmd_texture_release(tex);
   mmd_texture_release(target);
   mmd_buffer_release(sbuf);
   mmd_buffer_release(vbo);
   CHECK(f && f->bytes_live > 0, "the device's own buffers remain until it goes");
   mmd_device_release(dev);
   free(surface);
}

static void
test_abi_table(void)
{
   unsigned implemented = 0, bad = 0;
   for (unsigned i = 0; i < mmd_abi_count; i++) {
      bad += !mmd_abi[i].fn || strncmp(mmd_abi[i].name, "nmb_", 4) != 0;
      for (unsigned j = 0; j < i; j++)
         bad += strcmp(mmd_abi[i].name, mmd_abi[j].name) == 0;
      implemented += mmd_abi[i].implemented;
   }
   CHECK(bad == 0, "%u malformed or repeated ABI entries", bad);
   printf("mali-metal: the ABI has %u calls: %u implemented (M1's set), %u refuse with \"not supported\"\n",
          mmd_abi_count, implemented, mmd_abi_count - implemented);
   CHECK(mmd_abi_count >= 100 && implemented >= 40, "%u calls, %u implemented", mmd_abi_count, implemented);
}

static struct {
   unsigned calls;
   char call[64], reason[256];
} refusal;

static void
on_refusal(const char *call, const char *reason)
{
   refusal.calls++;
   snprintf(refusal.call, sizeof(refusal.call), "%s", call ? call : "(encoder)");
   snprintf(refusal.reason, sizeof(refusal.reason), "%s", reason);
}

/* The hook the frontend's dispatch installs: a refusal (a generated stub, an implemented call's MMD_REFUSE, the
 * encoder's "not supported") reaches it with the call; a failure that is not a refusal does not. */
static void
test_refusal_hook(void)
{
   mm_set_refusal_hook(on_refusal);
   NmbDevice *dev = mmd_device_open("fake", NULL);
   CHECK(dev && refusal.calls == 0, "a device opened without a refusal");
   CHECK(!mmd_device_open("vulkan", NULL) && refusal.calls == 1 && !strcmp(refusal.call, "device_open") &&
            strstr(refusal.reason, "not supported"),
         "device_open's refusal: %u %s %s", refusal.calls, refusal.call, refusal.reason);
   /* a call src/objects.c does not define: its generated stub */
   for (unsigned i = 0; i < mmd_abi_count; i++) {
      if (!mmd_abi[i].implemented && !strcmp(mmd_abi[i].name, "nmb_compute_pipeline_new")) {
         NmbComputePipeline *(*fn)(NmbDevice *, NmbFunction *) = (void *)mmd_abi[i].fn;
         CHECK(!fn(dev, NULL) && refusal.calls == 2 && !strcmp(refusal.call, "compute_pipeline_new"),
               "a stub's refusal: %u %s", refusal.calls, refusal.call);
      }
   }
   CHECK(refusal.calls == 2, "the stub of nmb_compute_pipeline_new was found and refused");
   mm_set_error("mali-metal: out of memory");
   CHECK(refusal.calls == 2, "a failure that is not a refusal does not reach the hook");
   mm_set_refusal_hook(NULL);
   mmd_device_release(dev);
}

void
mm_test_objects(void)
{
   mm_test_frame("fake", mm_objects_fake_gpu);
   test_abi_table();
   test_refusal_hook();
}
