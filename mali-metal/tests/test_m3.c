/* SPDX-License-Identifier: MIT */
/*
 * M3's calls through the ABI on the fake GPU: the device queries the frontend installs at device open (none may
 * refuse: a refusal there marks every process at its first launch), samplers through mali-metal/tables compared word
 * for word with PanVK v6's packing of the same state, empty scissors, the texture table's sixteen slots.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "genxml/gen_macros.h"
#include "lib/pan_encoder.h"

#include "mm_test.h"
#include "mmd_abi.h"
#include "mmt_tables.h"

static struct {
   unsigned calls;
   char call[64], reason[256];
} m3_refusal;

static void
m3_on_refusal(const char *call, const char *reason)
{
   m3_refusal.calls++;
   snprintf(m3_refusal.call, sizeof(m3_refusal.call), "%s", call ? call : "(encoder)");
   snprintf(m3_refusal.reason, sizeof(m3_refusal.reason), "%s", reason);
}

/* ---- device queries: as the frontend's installAnswers() and askAnswer() call them ---------------------------------- */

typedef const char *(*selector_fn)(size_t, uint32_t *);

/* The frontend's loop over the selectors: each count or flag asked once with no argument, each one with an argument
 * asked with a few. Returns the number of selectors that did not answer (0: the device opens without a refusal). */
static unsigned
install_answers(NmbDevice *dev, selector_fn list, unsigned *count)
{
   unsigned missing = 0;
   *count = 0;
   uint32_t kind = 99;
   for (size_t i = 0; list(i, &kind); i++, (*count)++) {
      const char *name = list(i, &kind);
      uint64_t v = 0;
      if (kind > 3) {
         missing++;
         continue;
      }
      if (kind <= 1) {
         if (!mmd_device_answer(dev, name, 0, &v))
            missing++;
         else if (kind == 1 && v > 1)
            missing++; /* a flag is 0 or 1 */
         continue;
      }
      static const uint64_t args[] = {0, 1, 4, 80, 1003, 3002, 5001};
      for (unsigned a = 0; a < sizeof(args) / sizeof(args[0]); a++) {
         /* minimumLinearTextureAlignmentForPixelFormat: of no linear format is a failure, not a refusal */
         if (!mmd_device_answer(dev, name, args[a], &v) && strncmp(name, "minimumLinear", 13) != 0)
            missing++;
      }
   }
   return missing;
}

/* A twin of the selector list: the real one with a name mali-metal has no answer for. */
static const char *
twin_list(size_t i, uint32_t *kind)
{
   if (i == 3) {
      *kind = 0;
      return "maxTextureWidth3D";
   }
   return mmd_device_answer_selector(i, kind);
}

static uint64_t
answer(NmbDevice *dev, const char *sel, uint64_t arg)
{
   uint64_t v = ~0ull;
   CHECK(mmd_device_answer(dev, sel, arg, &v), "%s(%llu): %s", sel, (unsigned long long)arg, mmd_last_error());
   return v;
}

static void
test_device_queries(void)
{
   m3_refusal.calls = 0;
   mm_set_refusal_hook(m3_on_refusal);
   NmbDevice *dev = mmd_device_open("fake", NULL);
   CHECK(dev, "device: %s", mmd_last_error());
   if (!dev) {
      mm_set_refusal_hook(NULL);
      return;
   }
   unsigned n = 0;
   const unsigned missing = install_answers(dev, mmd_device_answer_selector, &n);
   CHECK(missing == 0 && n >= 70, "the frontend's installAnswers: %u selectors, %u without an answer", n, missing);
   CHECK(m3_refusal.calls == 0, "no device query refuses (%u: %s %s)", m3_refusal.calls, m3_refusal.call,
         m3_refusal.reason);
   unsigned twin_n = 0;
   CHECK(install_answers(dev, twin_list, &twin_n) == 1, "twin: a selector without an answer is seen");
   CHECK(m3_refusal.calls == 0, "an unknown selector fails without a refusal (the frontend skips it)");

   /* the values the OS reads at setup: truthful for this driver */
   CHECK(answer(dev, "maxColorAttachments", 0) == MM_MAX_COLORS, "maxColorAttachments");
   CHECK(answer(dev, "maxFragmentTextures", 0) == MM_MAX_TEXTURES, "maxFragmentTextures");
   CHECK(answer(dev, "maxVertexTextures", 0) == 0, "no vertex textures");
   CHECK(answer(dev, "maxTextureWidth2D", 0) == 16384, "maxTextureWidth2D");
   CHECK(answer(dev, "gpuCoreCount", 0) == 18, "18 cores");
   CHECK(answer(dev, "isFramebufferReadSupported", 0) == 1, "framebuffer fetch");
   CHECK(answer(dev, "supportsTileShaders", 0) == 0 && answer(dev, "supportsExtendedXR10Formats", 0) == 0,
         "no tile shaders, no XR10");
   CHECK(answer(dev, "isDepth24Stencil8PixelFormatSupported", 0) == 0, "no depth24 stencil8");
   CHECK(answer(dev, "supportsFamily:", 1003) == 1 && answer(dev, "supportsFamily:", 1002) == 1 &&
            answer(dev, "supportsFamily:", 3002) == 1 && answer(dev, "supportsFamily:", 1004) == 0 &&
            answer(dev, "supportsFamily:", 5001) == 0,
         "the target families Apple1-3, Common1-2 and no other");
   CHECK(answer(dev, "supportsTextureSampleCount:", 1) == 1 && answer(dev, "supportsTextureSampleCount:", 4) == 0,
         "one sample");
   CHECK(answer(dev, "supportsPrimitiveType:", 3) == 1 && answer(dev, "supportsPrimitiveType:", 9) == 0,
         "triangles, no primitive type 9");
   CHECK(answer(dev, "minimumLinearTextureAlignmentForPixelFormat:", 80) == 64, "BGRA8's linear alignment");
   uint64_t v;
   CHECK(!mmd_device_answer(dev, "minimumLinearTextureAlignmentForPixelFormat:", 0, &v) && m3_refusal.calls == 0,
         "no linear texture of format 0: a failure, not a refusal");

   char text[512];
   CHECK(mmd_device_vendor_name(dev, text, sizeof(text)) == 3 && !strcmp(text, "ARM"), "vendor %s", text);
   const size_t len = mmd_device_family_waivers(dev, text, sizeof(text));
   CHECK(len > 0 && strstr(text, "Apple3: ") && strstr(text, "depth and stencil"), "waivers: %s", text);
   CHECK(mmd_device_family_waivers(dev, text, 8) == len && strlen(text) == 7, "waivers cut to the caller's size");
   uint64_t tg[3] = {0};
   CHECK(mmd_device_max_threads_per_threadgroup(dev, tg) && tg[0] == 256 && tg[2] == 256, "threads per group");
   uint64_t w[10];
   memset(w, 0xff, sizeof(w));
   CHECK(mmd_device_work_stats(dev, w) && w[0] == 0 && w[4] == 0 && w[5] == 0, "work stats of a new device");
   struct NmbShaderCacheStats cs;
   CHECK(mmd_device_shader_cache_stats(dev, &cs) && cs.hits == 0 && cs.rejected == 0, "shader cache stats");
   CHECK(mmd_device_work_counts_text(dev, text, sizeof(text)) && strstr(text, "pipelines 0"), "counts: %s", text);
   CHECK(mmd_last_warning(text, sizeof(text)) == 0 && !text[0] && mmd_take_message(text, sizeof(text)) == 0,
         "no runtime messages");
   /* a pipeline the driver refuses is counted as made and failed */
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   CHECK(!mmd_render_pipeline_new(dev, rpd), "a pipeline without functions refused");
   CHECK(mmd_device_work_stats(dev, w) && w[0] == 1 && w[4] == 1, "counted: %llu made, %llu failed",
         (unsigned long long)w[0], (unsigned long long)w[4]);
   free(rpd);
   mm_set_refusal_hook(NULL);
   mmd_device_release(dev);
}

/* ---- samplers: mali-metal/tables against PanVK v6 ------------------------------------------------------------------ */

/* PanVK v6's packing of the VkSamplerCreateInfo that says what a Metal sampler says (panvk_vX_sampler.c,
 * panvk_sampler_fill_desc, transcribed): mipmapped samplers only (Vulkan has no "not mipmapped"). One field differs by
 * design: Clamp integer array indices, which Gallium's panfrost (and the tables) keep at its default (true) and PanVK
 * clears; it acts on array textures only, which this driver does not make. The comparison takes it from ours. */
struct vk_like {
   bool min_linear, mag_linear, mip_linear, unnormalized, compare_enable;
   unsigned compare_op, wrap_s, wrap_t, wrap_r; /* VkCompareOp; mali wrap modes */
   float min_lod, max_lod;
   float border[4];
};

static void
panvk_sampler(const struct vk_like *i, uint32_t out[8])
{
   struct mali_sampler_packed p;
   pan_pack(&p, SAMPLER, cfg) {
      cfg.magnify_nearest = !i->mag_linear;
      cfg.minify_nearest = !i->min_linear;
      cfg.mipmap_mode = i->mip_linear ? MALI_MIPMAP_MODE_TRILINEAR : MALI_MIPMAP_MODE_NEAREST;
      cfg.normalized_coordinates = !i->unnormalized;
      cfg.clamp_integer_array_indices = false;
      if (!i->min_linear && !i->mag_linear)
         cfg.round_to_nearest_even = false;
      cfg.lod_bias = 0;
      cfg.minimum_lod = i->min_lod;
      cfg.maximum_lod = i->max_lod;
      /* 0 here: VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE (Metal's default) */
      cfg.wrap_mode_s = i->wrap_s ? i->wrap_s : MALI_WRAP_MODE_CLAMP_TO_EDGE;
      cfg.wrap_mode_t = i->wrap_t ? i->wrap_t : MALI_WRAP_MODE_CLAMP_TO_EDGE;
      cfg.wrap_mode_r = i->unnormalized || !i->wrap_r ? MALI_WRAP_MODE_CLAMP_TO_EDGE : i->wrap_r;
      cfg.seamless_cube_map = true;
      cfg.compare_function = i->compare_enable ? pan_flip_compare_func((enum mali_func)i->compare_op) : MALI_FUNC_NEVER;
      cfg.border_color_r = fui(i->border[0]);
      cfg.border_color_g = fui(i->border[1]);
      cfg.border_color_b = fui(i->border[2]);
      cfg.border_color_a = fui(i->border[3]);
   }
   memcpy(out, &p, 32);
}

static unsigned
sampler_diff(const uint32_t *ours, const uint32_t *panvk)
{
   unsigned d = 0;
   for (unsigned w = 0; w < 8; w++) {
      const uint32_t mask = w == 0 ? ~(1u << 26) : ~0u; /* word 0 bit 26: Clamp integer array indices */
      if ((ours[w] & mask) != (panvk[w] & mask) && getenv("MM_TEST_VERBOSE"))
         fprintf(stderr, "sampler word %u: 0x%08x, PanVK 0x%08x\n", w, ours[w], panvk[w]);
      d += (ours[w] & mask) != (panvk[w] & mask);
   }
   return d;
}

struct sampler_case {
   const char *name;
   struct NmbSamplerDescriptor m; /* Metal's */
   struct vk_like v;              /* the same, as Vulkan says it */
};

static void
test_samplers(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   const struct sampler_case cases[] = {
      {"trilinear, lod 0..4.5", {.min_filter = 1, .mag_filter = 1, .mip_filter = 2, .normalized = 1, .lod_max = 4.5f},
       {.min_linear = 1, .mag_linear = 1, .mip_linear = 1, .max_lod = 4.5f}},
      {"nearest levels, lod 1..1000, repeat",
       {.min_filter = 0, .mag_filter = 1, .mip_filter = 1, .s_address = 2, .t_address = 3, .r_address = 2,
        .normalized = 1, .lod_min = 1, .lod_max = 1000},
       {.mag_linear = 1, .wrap_s = MALI_WRAP_MODE_REPEAT, .wrap_t = MALI_WRAP_MODE_MIRRORED_REPEAT,
        .wrap_r = MALI_WRAP_MODE_REPEAT, .min_lod = 1, .max_lod = 1000}},
      {"compare less-equal, opaque white border",
       {.min_filter = 1, .mag_filter = 1, .mip_filter = 1, .s_address = 5, .t_address = 5, .border_color = 2,
        .compare = 3, .normalized = 1, .lod_max = 15},
       {.min_linear = 1, .mag_linear = 1, .compare_enable = 1, .compare_op = 3, .wrap_s = MALI_WRAP_MODE_CLAMP_TO_BORDER,
        .wrap_t = MALI_WRAP_MODE_CLAMP_TO_BORDER, .max_lod = 15, .border = {1, 1, 1, 1}}},
      {"clamp to zero, compare greater",
       {.min_filter = 0, .mag_filter = 0, .mip_filter = 1, .s_address = 4, .t_address = 4, .r_address = 4,
        .border_color = 2, .compare = 4, .normalized = 1},
       {.compare_enable = 1, .compare_op = 4, .wrap_s = MALI_WRAP_MODE_CLAMP_TO_BORDER,
        .wrap_t = MALI_WRAP_MODE_CLAMP_TO_BORDER, .wrap_r = MALI_WRAP_MODE_CLAMP_TO_BORDER}},
   };
   for (unsigned c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
      NmbSampler *s = mmd_sampler_new(dev, &cases[c].m);
      CHECK(s, "sampler \"%s\": %s", cases[c].name, mmd_last_error());
      if (!s)
         continue;
      const uint32_t *ours = mm_sampler_words(*(struct mm_sampler **)s);
      uint32_t ref[8];
      panvk_sampler(&cases[c].v, ref);
      const unsigned d = sampler_diff(ours, ref);
      CHECK(d == 0, "sampler \"%s\": %u words differ from PanVK's packing", cases[c].name, d);
      /* twins: PanVK's packing of a different state must be seen */
      struct vk_like t = cases[c].v;
      t.min_lod += 0.5f;
      panvk_sampler(&t, ref);
      CHECK(sampler_diff(ours, ref) > 0, "twin \"%s\": another minimum LOD is seen", cases[c].name);
      t = cases[c].v;
      t.compare_enable = !t.compare_enable;
      t.compare_op = t.compare_op ? t.compare_op : 1;
      panvk_sampler(&t, ref);
      CHECK(sampler_diff(ours, ref) > 0, "twin \"%s\": compare on or off is seen", cases[c].name);
      t = cases[c].v;
      t.mip_linear = !t.mip_linear;
      panvk_sampler(&t, ref);
      CHECK(sampler_diff(ours, ref) > 0, "twin \"%s\": the mip filter is seen", cases[c].name);
      mmd_sampler_release(s);
   }
   /* not mipmapped: level 0 only, the words M0's sampler packs (Gallium's form) */
   const struct NmbSamplerDescriptor plain = {.min_filter = 1, .mag_filter = 0, .s_address = 2, .normalized = 1,
                                              .lod_max = 1000};
   NmbSampler *s = mmd_sampler_new(dev, &plain);
   struct mm_sampler *m0 = mm_sampler_new(NULL, 1, 0, 2, 0);
   CHECK(s && m0 && !memcmp(mm_sampler_words(*(struct mm_sampler **)s), mm_sampler_words(m0), 32),
         "a sampler that is not mipmapped packs as M0's: %s", mmd_last_error());
   mm_sampler_destroy(m0);
   mmd_sampler_release(s);
   /* pixel coordinates */
   const struct NmbSamplerDescriptor pixels = {.min_filter = 0, .mag_filter = 0, .normalized = 0};
   s = mmd_sampler_new(dev, &pixels);
   CHECK(s && !(mm_sampler_words(*(struct mm_sampler **)s)[0] & (1u << 25)), "pixel coordinates: %s",
         mmd_last_error());
   mmd_sampler_release(s);
   /* anisotropy is lowered to 1 on this G72 revision: the descriptor is the isotropic one */
   struct NmbSamplerDescriptor aniso = cases[0].m;
   aniso.max_anisotropy = 8;
   s = mmd_sampler_new(dev, &aniso);
   uint32_t ref[8];
   panvk_sampler(&cases[0].v, ref);
   CHECK(s && sampler_diff(mm_sampler_words(*(struct mm_sampler **)s), ref) == 0, "anisotropy 8 samples isotropically");
   mmd_sampler_release(s);
   /* what the tables cannot say refuses by name */
   m3_refusal.calls = 0;
   mm_set_refusal_hook(m3_on_refusal);
   const struct NmbSamplerDescriptor bad = {.min_filter = 2, .mag_filter = 1, .normalized = 1};
   CHECK(!mmd_sampler_new(dev, &bad) && m3_refusal.calls == 1 && !strcmp(m3_refusal.call, "sampler_new"),
         "a min filter of 2 refuses by name: %s", mmd_last_error());
   mm_set_refusal_hook(NULL);
   mmd_device_release(dev);
}

/* ---- empty scissors and the texture table -------------------------------------------------------------------------- */

static void
test_scissor_and_slots(void)
{
   NmbDevice *dev = mmd_device_open("fake", NULL);
   if (!dev)
      return;
   const float v[] = {-1, -1, 0, 1, 1, -1, 1, 1, -1, 1, 0, 0, 1, 1, 1, 0};
   NmbBuffer *vbo = mmd_buffer_new(dev, sizeof(v), 0, v);
   struct NmbTextureDescriptor td = {.type = 2, .format = 80, .width = 64, .height = 64, .levels = 1, .samples = 1};
   NmbTexture *target = mmd_texture_new(dev, &td);
   NmbTexture *tex = mmd_texture_new(dev, &td);
   NmbLibrary *lib = mmd_library_new(dev, MM_BUILTIN_LIBRARY, strlen(MM_BUILTIN_LIBRARY), false);
   NmbFunction *vs = lib ? mmd_function_new(lib, "mm_vs_pos_uv") : NULL;
   NmbFunction *fs = lib ? mmd_function_new(lib, "mm_fs_solid") : NULL;
   struct NmbRenderPipelineDescriptor *rpd = calloc(1, sizeof(*rpd));
   rpd->vertex = vs;
   rpd->fragment = fs;
   rpd->colors[0] = (struct NmbColorAttachment){.format = 80, .write_mask = 0xf};
   rpd->vertex_inputs = 1;
   rpd->attributes[0] = (struct NmbVertexAttribute){29, 0, 0};
   rpd->attributes[1] = (struct NmbVertexAttribute){29, 8, 0};
   rpd->layouts[0] = (struct NmbVertexLayout){16, 1, 1};
   NmbRenderPipeline *rp = vs && fs ? mmd_render_pipeline_new(dev, rpd) : NULL;
   CHECK(vbo && target && tex && rp, "objects: %s", mmd_last_error());
   NmbQueue *q = mmd_queue_new(dev);
   struct NmbRenderPassDescriptor *pass = calloc(1, sizeof(*pass));
   pass->colors[0] = (struct NmbPassAttachment){.texture = target, .load = 2, .store = 1};
   pass->width = pass->height = 64;
   struct mm_fake_gpu *f = mm_objects_fake_gpu(dev);
   for (unsigned round = 0; round < 2 && rp; round++) {
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      NmbEncoder *enc = mmd_render_encoder_new(cb, pass);
      const uint64_t empty[4] = {8, 8, 0, 16}, real[4] = {0, 0, 32, 32};
      CHECK(enc && mmd_render_set_pipeline(enc, rp) && mmd_encoder_set_buffer(enc, 1, vbo, 0, 0),
            "encoder: %s", mmd_last_error());
      CHECK(mmd_render_set_scissor(enc, empty), "an empty scissor is taken: %s", mmd_last_error());
      CHECK(mmd_render_draw(enc, 4, 0, 4, 1, 0), "a draw inside an empty scissor: %s", mmd_last_error());
      if (round == 1) {
         CHECK(mmd_render_set_scissor(enc, real), "a scissor again: %s", mmd_last_error());
         CHECK(mmd_render_draw(enc, 4, 0, 4, 1, 0), "a draw: %s", mmd_last_error());
      }
      CHECK(mmd_encoder_set_texture(enc, 2, tex, 15) && mmd_encoder_set_sampler(enc, 2, NULL, 15),
            "texture and sampler slot 15: %s", mmd_last_error());
      CHECK(!mmd_encoder_set_texture(enc, 2, tex, 16) && strstr(mmd_last_error(), "not supported"),
            "slot 16 refuses by name");
      CHECK(mmd_encoder_end(enc) && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 1000) == 0,
            "commit: %s", mmd_last_error());
      const unsigned k = f ? f->nr_submits : 0;
      CHECK(k == round + 1 && (round == 0 ? f->submits[k - 1].vtc_jc == 0 : f->submits[k - 1].vtc_jc != 0),
            "round %u: the empty scissor's draw is skipped, the next one drawn", round);
      if (round == 1 && k == 2) {
         char *text = NULL;
         CHECK(mm_test_decode(f, f->submits[1].vtc_jc, &text), "pandecode after an empty scissor:\n%s", text);
         free(text);
      }
      mmd_command_buffer_release(cb);
   }
   free(pass);
   free(rpd);
   mmd_queue_release(q);
   mmd_render_pipeline_release(rp);
   mmd_function_release(vs);
   mmd_function_release(fs);
   mmd_library_release(lib);
   mmd_texture_release(tex);
   mmd_texture_release(target);
   mmd_buffer_release(vbo);
   mmd_device_release(dev);
}

void
mm_test_m3(void)
{
   test_device_queries();
   test_samplers();
   test_scissor_and_slots();
}
