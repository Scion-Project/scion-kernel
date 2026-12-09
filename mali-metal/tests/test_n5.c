/* SPDX-License-Identifier: MIT */
/*
 * What N5 (backboardd on mali-metal, phone 1, 9 December) and the replay of its pipeline journal through mm-pipelines
 * with QuartzCore's own library found, each with the shader shape that reaches it and a twin that tells the fix from
 * its absence:
 *
 *   - a vertex function whose position.w is computed: Bifrost's noperspective sysval, which the pipeline answers from
 *     its fragment function (as PanVK inlines it); without, "Unhandled intrinsic load_noperspective_varyings_pan";
 *   - [[vertex_id]] and [[instance_id]] on v6: the raw vertex offset and the base instance, FAU words 3 and 7;
 *   - vertex formats past Float1..4 (QuartzCore's colours are Half4);
 *   - a specialized function whose constant data the front end's folding rebuilds (a use-after-free under ASan).
 *
 * The GLSL type cache (the crash N5 died of) is test_compute.c's mm_test_scratch, run first.
 */
#include <stdlib.h>
#include <string.h>

#include "mm_private.h"
#include "mm_test.h"
#include "mm_tri_air.h"
#include "mmd_abi.h"

#include "lib/pan_format.h"
#include "util/format/u_format.h"

static const void *
n5_cpu(struct mm_fake_gpu *f, uint64_t gpu, uint64_t size)
{
   const struct mm_bo *bo = mm_fake_gpu_find(f, gpu, size);
   return bo ? (const char *)bo->cpu + (gpu - bo->gpu) : NULL;
}

/* the vertex function compiled against a fragment function: its code */
static bool
vs_code(struct mm_device *dev, struct mm_fake_gpu *f, const struct mm_air_function *vs, const struct mm_air_function *fs,
        void **code, uint32_t *size)
{
   struct pan_varying_layout layout;
   struct mm_shader sh;
   if (!mm_compile_air(dev, vs, fs, NULL, &layout, NULL, &sh))
      return false;
   const void *c = n5_cpu(f, sh.code, sh.code_size);
   *code = c ? malloc(sh.code_size) : NULL;
   if (*code)
      memcpy(*code, c, sh.code_size);
   *size = sh.code_size;
   return *code != NULL;
}

static void
test_noperspective(void)
{
   struct mm_fake_gpu *f = mm_fake_gpu_new();
   struct mm_device *dev = mm_device_new(&f->gpu);
   struct mm_air_library *vl = mm_air_library_new(mm_vid_vs_bc, mm_vid_vs_bc_size, true);
   struct mm_air_library *fl = mm_air_library_new(mm_np_fs_bc, mm_np_fs_bc_size, true);
   struct mm_air_function *vs = vl ? mm_air_function_new(vl, "mm_vid_vs") : NULL;
   struct mm_air_function *np = fl ? mm_air_function_new(fl, "mm_np_fs") : NULL;
   struct mm_air_library *sl = mm_air_library_new(mm_sm_fs_bc, mm_sm_fs_bc_size, true);
   struct mm_air_function *sm = sl ? mm_air_function_new(sl, "mm_sm_fs") : NULL;
   CHECK(vs && np && sm, "mm_vid_vs, mm_np_fs, mm_sm_fs: %s", mm_last_error());
   void *a = NULL, *b = NULL, *c = NULL;
   uint32_t na = 0, nb = 0, nc = 0;
   CHECK(vs && np && vs_code(dev, f, vs, np, &a, &na), "a vertex function with a computed w against a no_perspective "
         "fragment input compiles: %s", mm_last_error());
   CHECK(vs && sm && vs_code(dev, f, vs, sm, &b, &nb), "and against a perspective one: %s", mm_last_error());
   CHECK(vs && vs_code(dev, f, vs, NULL, &c, &nc), "and with no fragment function: %s", mm_last_error());
   CHECK(a && b && (na != nb || memcmp(a, b, na)), "twin: the no_perspective output is multiplied by w only against "
         "mm_np_fs (%u and %u bytes of code)", na, nb);
   CHECK(b && c && nb == nc && !memcmp(b, c, nb), "a perspective input asks the vertex function for what no fragment "
         "function does");
   free(a);
   free(b);
   free(c);
   /* the fragment side: a no_perspective input divided by w (pan_nir_lower_noperspective_fs), compiled against it */
   struct pan_varying_layout layout;
   struct mm_shader vsh, fsh;
   const enum pipe_format rts[MM_MAX_COLORS] = {PIPE_FORMAT_B8G8R8A8_UNORM};
   CHECK(vs && np && mm_compile_air(dev, vs, np, NULL, &layout, NULL, &vsh) &&
            mm_compile_air(dev, np, vs, &layout, NULL, rts, &fsh) && fsh.info.varyings.noperspective != 0,
         "mm_np_fs reads its input without perspective (mask 0x%x): %s", np ? fsh.info.varyings.noperspective : 0,
         mm_last_error());
   mm_air_function_destroy(vs);
   mm_air_function_destroy(np);
   mm_air_function_destroy(sm);
   mm_air_library_destroy(vl);
   mm_air_library_destroy(fl);
   mm_air_library_destroy(sl);
   mm_device_destroy(dev);
   mm_fake_gpu_destroy(f);
}

/* the vertex job's push uniforms in the first submission past `from` */
static const uint32_t *
vertex_push(struct mm_fake_gpu *f, unsigned from, unsigned *nwords)
{
   for (unsigned s = from; s < f->nr_submits; s++) {
      for (uint64_t jc = f->submits[s].vtc_jc; jc;) {
         const void *job = n5_cpu(f, jc, pan_size(COMPUTE_JOB));
         if (!job)
            return NULL;
         pan_section_unpack(job, COMPUTE_JOB, HEADER, h);
         if (h.type == MALI_JOB_TYPE_VERTEX) {
            pan_section_unpack(job, COMPUTE_JOB, DRAW, d);
            *nwords = 8;
            return d.push_uniforms ? n5_cpu(f, d.push_uniforms, 32) : NULL;
         }
         jc = h.next;
      }
   }
   return NULL;
}

static void
test_vertex_id(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   NmbLibrary *vl = mmd_library_new(dev, mm_vid_vs_bc, mm_vid_vs_bc_size, true);
   NmbLibrary *fl = mmd_library_new(dev, mm_np_fs_bc, mm_np_fs_bc_size, true);
   NmbFunction *vs = vl ? mmd_function_new(vl, "mm_vid_vs") : NULL;
   NmbFunction *fs = fl ? mmd_function_new(fl, "mm_np_fs") : NULL;
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = 80, .write_mask = 0xf};
   NmbRenderPipeline *rp = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
   CHECK(rp, "a pipeline of [[vertex_id]], [[instance_id]], a computed w and a no_perspective input: %s",
         mmd_last_error());
   struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = 64, .height = 64, .levels = 1, .samples = 1};
   NmbTexture *target = mmd_texture_new(dev, &td);
   const uint16_t idx[3] = {7, 9, 8};
   NmbBuffer *ib = mmd_buffer_new(dev, sizeof(idx), 0, idx);
   NmbQueue *q = mmd_queue_new(dev);
   struct NmbRenderPassDescriptor *pass = calloc(1, sizeof(*pass));
   pass->colors[0] = (struct NmbPassAttachment){.texture = target, .load = 2, .store = 1};
   pass->width = pass->height = 64;
   for (unsigned indexed = 0; indexed < 2 && rp; indexed++) {
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      NmbEncoder *e = mmd_render_encoder_new(cb, pass);
      const unsigned subs = f->nr_submits;
      CHECK(e && mmd_render_set_pipeline(e, rp) &&
               (indexed ? mmd_render_draw_indexed(e, 3, 3, 0 /* UInt16 */, ib, 0, 1, 2, 0)
                        : mmd_render_draw(e, 3, 5, 3, 1, 0)) &&
               mmd_encoder_end(e) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0,
            "%s draw: %s", indexed ? "an indexed" : "a", mmd_last_error());
      unsigned n = 0;
      const uint32_t *w = vertex_push(f, subs, &n);
      const uint32_t want = indexed ? 7 + 2 : 5;
      CHECK(w && w[3] == want && w[7] == 0, "%s: FAU word 3, the raw vertex offset, is %u (vertexStart, or the lowest "
            "index plus baseVertex, as PanVK's raw_offset); word 7, the base instance, 0 (%u, %u)",
            indexed ? "indexed" : "plain", want, w ? w[3] : 0, w ? w[7] : 0);
      mmd_command_buffer_release(cb);
   }
   free(pass);
   mmd_queue_release(q);
   mmd_buffer_release(ib);
   mmd_texture_release(target);
   mmd_render_pipeline_release(rp);

   /* a specialized function whose constant data folds away: the front end's info must not point at freed memory */
   NmbLibrary *cl = mmd_library_new(dev, mm_fcfold_fs_bc, mm_fcfold_fs_bc_size, true);
   const int32_t two = 2;
   const struct NmbConstant k = {.type = 29 /* MTLDataTypeInt */, .name = "pick", .bytes = &two, .length = 4};
   NmbFunction *ff = cl ? mmd_function_new_specialized(cl, "mm_fcfold_fs", &k, 1) : NULL;
   rpd->fragment = ff;
   NmbRenderPipeline *rp2 = ff ? mmd_render_pipeline_new(dev, rpd) : NULL;
   CHECK(rp2, "mm_fcfold_fs specialized (pick 2) builds, its folded constant data kept, not freed: %s",
         mmd_last_error());
   mmd_render_pipeline_release(rp2);
   mmd_function_release(ff);
   mmd_library_release(cl);
   free(rpd);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_library_release(vl);
   mmd_library_release(fl);
   mmd_device_release(dev);
}

static void
test_vertex_formats(void)
{
   unsigned taken = 0;
   bool all_fetchable = true;
   for (uint32_t m = 0; m < 64; m++) {
      const enum pipe_format p = mm_vertex_pipe_format(m);
      if (p == PIPE_FORMAT_NONE)
         continue;
      taken++;
      const struct pan_format *pf = GENX(pan_format_from_pipe_format)(p);
      all_fetchable &= pf && (pf->bind & PAN_BIND_VERTEX_BUFFER) && pf->hw;
   }
   CHECK(all_fetchable && taken >= 48, "%u Metal vertex formats taken, each one Bifrost fetches", taken);
   CHECK(mm_vertex_pipe_format(27) == PIPE_FORMAT_R16G16B16A16_FLOAT && mm_vertex_pipe_format(25) == PIPE_FORMAT_R16G16_FLOAT &&
            mm_vertex_pipe_format(9) == PIPE_FORMAT_R8G8B8A8_UNORM && mm_vertex_pipe_format(42) == PIPE_FORMAT_B8G8R8A8_UNORM &&
            mm_vertex_pipe_format(53) == PIPE_FORMAT_R16_FLOAT && mm_vertex_pipe_format(31) == PIPE_FORMAT_R32G32B32A32_FLOAT,
         "Half4 (QuartzCore's colours), Half2, UChar4Normalized, its BGRA twin, Half, Float4");
   CHECK(mm_vertex_pipe_format(0) == PIPE_FORMAT_NONE && mm_vertex_pipe_format(43) == PIPE_FORMAT_NONE &&
            mm_vertex_pipe_format(44) == PIPE_FORMAT_NONE && mm_vertex_pipe_format(56) == PIPE_FORMAT_NONE,
         "Invalid, the values Metal does not define, and past the last: none");

   /* through the ABI: a Half4 colour attribute beside a Float2 position (the built-in pos/uv vertex function) */
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   NmbLibrary *lib = mmd_library_new(dev, MM_BUILTIN_LIBRARY, strlen(MM_BUILTIN_LIBRARY), false);
   NmbFunction *vs = lib ? mmd_function_new(lib, "mm_vs_pos_uv") : NULL;
   NmbFunction *fs = lib ? mmd_function_new(lib, "mm_fs_solid") : NULL;
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = 80, .write_mask = 0xf};
   rpd->vertex_inputs = 1;
   rpd->attributes[0] = (struct NmbVertexAttribute){29, 0, 0};
   rpd->attributes[1] = (struct NmbVertexAttribute){25 /* Half2 */, 8, 0};
   rpd->layouts[0] = (struct NmbVertexLayout){12, 1, 1};
   NmbRenderPipeline *rp = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
   CHECK(rp, "a Half2 attribute: %s", mmd_last_error());
   mmd_render_pipeline_release(rp);
   rpd->attributes[1].format = 43;
   CHECK(!mmd_render_pipeline_new(dev, rpd) && strstr(mmd_last_error(), "vertex attribute 1 (format 43"),
         "a vertex format Metal does not define refuses by name: %s", mmd_last_error());
   free(rpd);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_library_release(lib);
   mmd_device_release(dev);
}

void
mm_test_n5(void)
{
   test_noperspective();
   test_vertex_id();
   test_vertex_formats();
}
