/* SPDX-License-Identifier: MIT */
/*
 * N10: the vertex job that never completed. Every frame of backboardd's first launch on mali-metal (N9, N10) hung in
 * job 4 of its first pass -- the vertex job of draw 2, the first draw whose vertex function reads stage_in
 * attributes (QuartzCore's fixed_vert_lph_spc, specialised: attributes 0, 1 and 3 of a four-attribute vertex
 * descriptor). Its renderer state said 3 attributes, the count of those it reads, while its LD_ATTR of attribute 3
 * uses the index Metal gave it: past the count. The count is the last index read + 1 now, as PanVK patches it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mm_private.h"
#include "mm_test.h"
#include "mmd_abi.h"
#include "mm_tri_air.h"

static const void *
n10_cpu(struct mm_fake_gpu *f, uint64_t gpu, uint64_t size)
{
   const struct mm_bo *bo = mm_fake_gpu_find(f, gpu, size);
   return bo ? (const char *)bo->cpu + (gpu - bo->gpu) : NULL;
}

/* the first vertex job past submission FROM: its renderer state and its attribute records */
static bool
vertex_job(struct mm_fake_gpu *f, unsigned from, uint64_t *rsd, uint64_t *attrs)
{
   for (unsigned s = from; s < f->nr_submits; s++)
      for (uint64_t jc = f->submits[s % MM_FAKE_MAX_SUBMITS].vtc_jc; jc;) {
         const void *job = n10_cpu(f, jc, pan_size(COMPUTE_JOB));
         if (!job)
            return false;
         pan_section_unpack(job, COMPUTE_JOB, HEADER, h);
         if (h.type == MALI_JOB_TYPE_VERTEX) {
            pan_section_unpack(job, COMPUTE_JOB, DRAW, d);
            *rsd = d.state;
            *attrs = d.attributes;
            return true;
         }
         jc = h.next;
      }
   return false;
}

static NmbRenderPipeline *
hole_pipeline(NmbDevice *dev, NmbFunction *vs, NmbFunction *fs, unsigned attributes)
{
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = 80, .write_mask = 0xf};
   rpd->vertex_inputs = 1;
   /* position at 0, a float2 nobody reads at 8, uv at 8 too (attribute 2): a stride of 16 */
   for (unsigned i = 0; i < attributes; i++)
      rpd->attributes[i] = (struct NmbVertexAttribute){29, i ? 8 : 0, 0};
   rpd->layouts[0] = (struct NmbVertexLayout){16, 1, 1};
   NmbRenderPipeline *rp = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
   free(rpd);
   return rp;
}

static void
test_attribute_holes(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   NmbLibrary *vl = mmd_library_new(dev, mm_ahole_vs_bc, mm_ahole_vs_bc_size, true);
   NmbLibrary *fl = mmd_library_new(dev, mm_tint_fs_bc, mm_tint_fs_bc_size, true);
   NmbFunction *vs = vl ? mmd_function_new(vl, "mm_ahole_vs") : NULL;
   NmbFunction *fs = fl ? mmd_function_new(fl, "mm_tint_fs") : NULL;
   CHECK(vs && fs, "mm_ahole_vs (attributes 0 and 2) and mm_tint_fs: %s", mmd_last_error());

   /* A vertex descriptor of two attributes leaves attribute 2 without a record: refused, by name (Metal's
    * validation refuses it too), not a job reading past its records. */
   NmbRenderPipeline *short_rp = hole_pipeline(dev, vs, fs, 2);
   CHECK(!short_rp && strstr(mmd_last_error(), "reads attribute 2, the vertex descriptor gives 2"),
         "two attributes for a function that reads attribute 2: refused (%s)", short_rp ? "built" : mmd_last_error());
   mmd_render_pipeline_release(short_rp);

   NmbRenderPipeline *rp = hole_pipeline(dev, vs, fs, 3);
   CHECK(rp, "three attributes: the pipeline builds: %s", mmd_last_error());
   struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = 64, .height = 64, .levels = 1, .samples = 1};
   NmbTexture *target = mmd_texture_new(dev, &td);
   const float pos[16] = {-1, -1, 0, 0, 1, -1, 1, 0, -1, 1, 0, 1, 1, 1, 1, 1};
   NmbBuffer *vbo = mmd_buffer_new(dev, sizeof(pos), 0, pos);
   const float offset[2] = {0, 0}, tint[4] = {1, 1, 1, 1};
   NmbQueue *q = mmd_queue_new(dev);
   struct NmbRenderPassDescriptor *pass = calloc(1, sizeof(*pass));
   pass->colors[0] = (struct NmbPassAttachment){.texture = target, .load = 2, .store = 1};
   pass->width = pass->height = 64;
   NmbCommandBuffer *cb = rp ? mmd_command_buffer_new(q) : NULL;
   NmbEncoder *e = cb ? mmd_render_encoder_new(cb, pass) : NULL;
   const unsigned subs = f->nr_submits;
   const bool ok = e && mmd_render_set_pipeline(e, rp) && mmd_encoder_set_buffer(e, 1, vbo, 0, 0) &&
                   mmd_encoder_set_bytes(e, 1, offset, sizeof(offset), 1) &&
                   mmd_encoder_set_bytes(e, 2, tint, sizeof(tint), 0);
   CHECK(ok && mmd_render_draw(e, 4, 0, 4, 1, 0) && mmd_encoder_end(e) && mmd_command_buffer_commit(cb) &&
            mmd_command_buffer_wait(cb, 1000) == 0,
         "the draw: %s", mmd_last_error());

   uint64_t rsd = 0, attrs = 0;
   const bool found = ok && vertex_job(f, subs, &rsd, &attrs);
   const void *r = found ? n10_cpu(f, rsd, pan_size(RENDERER_STATE)) : NULL;
   CHECK(r, "the vertex job and its renderer state");
   if (r) {
      pan_unpack((const struct mali_renderer_state_packed *)r, RENDERER_STATE, s);
      /* the function reads two attributes, the last of them index 2: the count bounds the index, so 3 (before: 2,
       * and its LD_ATTR of attribute 2 was past it) */
      CHECK(s.shader.attribute_count == 3,
            "the renderer state's attribute count is the last index read + 1: 3 (it reads 2 attributes, 0 and 2), %u",
            s.shader.attribute_count);
   }
   /* every index below the count has a record: attribute 2 reads uv, at 8 bytes in the vertex buffer */
   unsigned recorded = 0, uv_ok = 0;
   for (unsigned i = 0; found && i < 3; i++) {
      const void *w = n10_cpu(f, attrs + i * pan_size(ATTRIBUTE), pan_size(ATTRIBUTE));
      if (!w)
         continue;
      pan_unpack((const struct mali_attribute_packed *)w, ATTRIBUTE, a);
      recorded += (a.format >> 12) != 0;
      uv_ok += i == 2 && a.offset == 8 && a.buffer_index == 0;
   }
   CHECK(recorded == 3 && uv_ok == 1, "records 0..2 have formats (%u), record 2 is uv at 8 in buffer 0 (%u)", recorded,
         uv_ok);
   char *text = NULL;
   CHECK(subs < f->nr_submits && mm_test_decode(f, f->submits[subs % MM_FAKE_MAX_SUBMITS].vtc_jc, &text),
         "pandecode accepts the chain:\n%s", text ? text : "");
   free(text);

   if (cb)
      mmd_command_buffer_release(cb);
   free(pass);
   mmd_queue_release(q);
   mmd_buffer_release(vbo);
   mmd_texture_release(target);
   mmd_render_pipeline_release(rp);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_library_release(vl);
   mmd_library_release(fl);
   mmd_device_release(dev);
}


/* N10.2: a pass of more than 128 ranges (backboardd's, at the first touch after the display slept) synced the whole of
 * every imported buffer of the process -- N10.1's SIGSEGV over one its owner had unmapped. The list grows now: 200
 * draws of 200 vertex buffers name each one, and no "all". Twin: ranges that overlap or touch are one. */
static void
test_many_uses(void)
{
   struct mm_fake_gpu *f = mm_fake_gpu_new();
   struct mm_gpu *g = &f->gpu;
   struct mm_device *dev = mm_device_new(g);
   CHECK(dev, "device: %s", mm_last_error());
   if (!dev) {
      mm_fake_gpu_destroy(f);
      return;
   }
   enum { N = 200 };
   struct mm_bo target = {0}, *vb = calloc(N, sizeof(*vb));
   bool ok = g->ops->bo_new(g->impl, 64 * 64 * 4, false, "target", &target);
   for (unsigned i = 0; ok && i < N; i++)
      ok = g->ops->bo_new(g->impl, 4096, false, "vb", &vb[i]);
   struct mm_image *rt = ok ? mm_image_new(dev, MM_FMT_BGRA8_UNORM, 64, 64, target.gpu, 64 * 4) : NULL;
   struct mm_pipeline_desc pdesc = {
      .vs = MM_VS_POS_UV,
      .fs = MM_FS_SOLID,
      .color_formats = {MM_FMT_BGRA8_UNORM},
      .attribute_count = 2,
      .attributes = {{29, 0, 0}, {29, 8, 0}},
      .buffer_stride = {16},
   };
   struct mm_pipeline *pipe = rt ? mm_pipeline_new(dev, &pdesc) : NULL;
   CHECK(pipe, "the pipeline: %s", mm_last_error());
   struct mm_pass_desc pd = {.colors = {{.image = rt, .load = MM_LOAD_CLEAR, .store = MM_STORE_STORE}}};
   struct mm_pass *pass = pipe ? mm_pass_begin(dev, &pd) : NULL;
   unsigned drawn = 0;
   for (unsigned i = 0; pass && i < N; i++) {
      struct mm_draw d = {.pipeline = pipe, .primitive = MM_PRIM_TRIANGLE, .vertex_count = 3,
                          .vertex_buffers = {vb[i].gpu}, .vertex_buffer_size = {64}};
      drawn += mm_pass_draw(pass, &d);
   }
   CHECK(drawn == N, "%u of %u draws: %s", drawn, N, mm_last_error());
   const struct mm_range *ur = NULL;
   bool all = true;
   const unsigned nu = pass ? mm_pass_uses(pass, &ur, &all) : 0;
   unsigned covered = 0;
   for (unsigned i = 0; i < N; i++)
      for (unsigned j = 0; j < nu; j++)
         if (ur[j].gpu <= vb[i].gpu && vb[i].gpu + 64 <= ur[j].gpu + ur[j].size && !ur[j].written) {
            covered++;
            break;
         }
   bool target_written = false;
   for (unsigned j = 0; j < nu; j++)
      target_written |= ur[j].gpu <= target.gpu && target.gpu < ur[j].gpu + ur[j].size && ur[j].written;
   CHECK(!all && nu > 128 && covered == N && target_written,
         "the pass names its own ranges: %u of them (more than 128), all %u vertex buffers read (%u), the target "
         "written (%d), not every imported buffer (%d)",
         nu, N, covered, target_written, all);
   mm_pass_destroy(pass);

   /* twin: the same buffer at overlapping and touching ranges, and a separate one: two ranges */
   pass = pipe ? mm_pass_begin(dev, &pd) : NULL;
   const uint64_t at[3][2] = {{vb[0].gpu, 128}, {vb[0].gpu + 64, 128}, {vb[0].gpu + 192, 64}};
   for (unsigned i = 0; pass && i < 3; i++) {
      struct mm_draw d = {.pipeline = pipe, .primitive = MM_PRIM_TRIANGLE, .vertex_count = 3,
                          .vertex_buffers = {at[i][0]}, .vertex_buffer_size = {(uint32_t)at[i][1]}};
      mm_pass_draw(pass, &d);
   }
   const unsigned n2 = pass ? mm_pass_uses(pass, &ur, &all) : 0;
   bool merged = false;
   for (unsigned j = 0; j < n2; j++)
      merged |= ur[j].gpu == vb[0].gpu && ur[j].size == 256 && !ur[j].written;
   CHECK(n2 == 2 && merged && !all, "twin: overlapping and touching ranges are one (%u ranges, [+0, +256) %d)", n2,
         merged);
   mm_pass_destroy(pass);

   mm_pipeline_destroy(pipe);
   mm_image_destroy(rt);
   for (unsigned i = 0; i < N; i++)
      if (vb[i].gpu)
         g->ops->bo_free(g->impl, &vb[i]);
   free(vb);
   if (target.gpu)
      g->ops->bo_free(g->impl, &target);
   mm_device_destroy(dev);
   mm_fake_gpu_destroy(f);
}

void
mm_test_n10(void)
{
   test_attribute_holes();
   test_many_uses();
}
