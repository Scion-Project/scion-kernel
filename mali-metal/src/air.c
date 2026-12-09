/* SPDX-License-Identifier: MIT */
/*
 * Metal shaders: a library's AIR (the LLVM bitcode inside a .metallib, or bare) through the AIR front end
 * (tools/mesa/air: air_to_nir, air_lower_panfrost_nir) into the same Panfrost pipeline the built-in shaders take
 * (src/shaders.c: pan_preprocess_nir, the varying layout, pan_postprocess_nir, the viewport sysvals,
 * pan_shader_compile, pan_shader_prepare_rsd). What comes out is the same struct mm_shader.
 *
 * Linking is by name, as Metal links: a fragment input takes the slot of the vertex output whose AIR name
 * (air.vertex_output / air.fragment_input, "generated(...)" or user(...)) it carries, whatever order the two
 * functions declare them in. A vertex attribute's NIR base is its Metal [[attribute(n)]] index, so the encoder's
 * ATTRIBUTE record n is the vertex descriptor's attribute n.
 *
 * Compiled shaders are cached on disk, under the cache directory the frontend gives nmb_device_open (beside
 * metal2vulkan's own cache), in <cache>/mali-metal/<key>.bin: the key a BLAKE3 hash of everything the binary depends
 * on (the cache version, this compiler's struct sizes, the GPU id, the stage, the bitcode, the entry point, the
 * function constants and, for a fragment function, the vertex function's varying layout and names); the entry a
 * header, the pan_shader_info, the varying layout and the code, with a BLAKE3 hash of the payload that is checked on
 * every load (an entry that does not match is a miss, and is rewritten). Writes go to a temporary file renamed into
 * place, so a reader never sees half an entry.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mm_private.h"

#include "compiler/nir/nir_builder.h"
#include "lib/pan_blend.h"
#include "lib/pan_shader.h"
#include "nir_air.h"
#include "util/mesa-blake3.h"
#include "util/ralloc.h"
#include "util/u_dynarray.h"

/* Bump when what a cache entry holds, or how a binary is made from AIR, changes (a new Mesa pin or patch too). */
#define MM_CACHE_VERSION 4 /* 2: pan_shader_info.ubo_mask is the constant buffers read (M2); 3: constant data;
                            * 4: a fragment function's key holds its targets' formats (framebuffer fetch) */
static const char mm_cache_magic[8] = "mmshade1";

struct mm_air_library {
   void *ctx;
   unsigned count;
   const char **names;
   const void **bitcode;
   size_t *size;
};

struct mm_air_function {
   void *ctx;
   const void *bitcode;
   size_t size;
   const char *entry;
   mesa_shader_stage stage;
   struct air_shader_info info; /* the interface: stage, varyings, attributes, resources */
   struct air_constant_value *constants;
   unsigned num_constants;
   /* specialized (nmb_function_new_specialized): the values, and the hash of (bitcode, entry, values) for the key */
   struct air_function_constant_value *fc_values;
   unsigned num_fc_values;
   bool specialized;
   uint8_t fc_hash[32];
};

static const nir_shader_compiler_options *
mm_air_nir_options(mesa_shader_stage stage)
{
   return pan_get_nir_shader_compiler_options(6, stage == MESA_SHADER_NONE ? MESA_SHADER_FRAGMENT : stage, false);
}

/* ---- libraries and functions ------------------------------------------------------------------------------- */

struct mm_air_library *
mm_air_library_new(const void *bytes, size_t size, bool bare_air)
{
   if (!bytes || !size) {
      mm_set_error("mali-metal: an empty library");
      return NULL;
   }
   void *ctx = ralloc_context(NULL);
   struct mm_air_library *l = rzalloc(ctx, struct mm_air_library);
   l->ctx = ctx;
   void *copy = ralloc_memdup(ctx, bytes, size);
   if (bare_air) {
      /* One module: its entry point is its name. */
      struct air_shader_info info;
      const char *err = NULL;
      struct air_to_nir_options opts = {.interface_only = true};
      if (!air_to_nir(ctx, copy, size, NULL, &opts, mm_air_nir_options(MESA_SHADER_FRAGMENT), &info, &err)) {
         mm_set_error("mali-metal: not supported: AIR module: %s", err ? err : "unreadable");
         ralloc_free(ctx);
         return NULL;
      }
      l->count = 1;
      l->names = ralloc_array(ctx, const char *, 1);
      l->bitcode = ralloc_array(ctx, const void *, 1);
      l->size = ralloc_array(ctx, size_t, 1);
      l->names[0] = ralloc_strdup(ctx, info.entry_point);
      l->bitcode[0] = copy;
      l->size[0] = size;
      return l;
   }
   struct air_metallib lib;
   const char *err = NULL;
   if (!air_metallib_parse(ctx, copy, size, &lib, &err)) {
      mm_set_error("mali-metal: not supported: metallib: %s", err ? err : "unreadable");
      ralloc_free(ctx);
      return NULL;
   }
   l->count = lib.num_functions;
   l->names = ralloc_array(ctx, const char *, lib.num_functions);
   l->bitcode = ralloc_array(ctx, const void *, lib.num_functions);
   l->size = ralloc_array(ctx, size_t, lib.num_functions);
   for (unsigned i = 0; i < lib.num_functions; i++) {
      l->names[i] = lib.functions[i].name;
      l->bitcode[i] = lib.functions[i].bitcode;
      l->size[i] = lib.functions[i].bitcode_size;
   }
   return l;
}

void
mm_air_library_destroy(struct mm_air_library *l)
{
   if (l)
      ralloc_free(l->ctx);
}

unsigned
mm_air_library_count(const struct mm_air_library *l)
{
   return l->count;
}

const char *
mm_air_library_name(const struct mm_air_library *l, unsigned i)
{
   return i < l->count ? l->names[i] : NULL;
}

struct mm_air_function *
mm_air_function_new(const struct mm_air_library *l, const char *name)
{
   unsigned i = 0;
   while (i < l->count && (!name || strcmp(l->names[i], name)))
      i++;
   if (i == l->count) {
      mm_set_error("mali-metal: no function \"%s\" in the library", name ? name : "(null)");
      return NULL;
   }
   void *ctx = ralloc_context(NULL);
   struct mm_air_function *f = rzalloc(ctx, struct mm_air_function);
   f->ctx = ctx;
   f->bitcode = ralloc_memdup(ctx, l->bitcode[i], l->size[i]); /* a function outlives its library */
   f->size = l->size[i];
   f->entry = ralloc_strdup(ctx, l->names[i]);
   const char *err = NULL;
   struct air_to_nir_options opts = {.interface_only = true};
   if (!air_to_nir(ctx, f->bitcode, f->size, f->entry, &opts, mm_air_nir_options(MESA_SHADER_FRAGMENT), &f->info,
                   &err)) {
      mm_set_error("mali-metal: not supported: function %s: %s", f->entry, err ? err : "unreadable");
      ralloc_free(ctx);
      return NULL;
   }
   f->stage = f->info.stage;
   /* Function constants: the module's own list, each at zero until nmb_function_new_specialized (M2) gives values. */
   f->num_constants = air_module_function_constants(ctx, f->bitcode, f->size, &f->constants);
   return f;
}

struct mm_air_function *
mm_air_function_specialize(const struct mm_air_library *l, const char *name, const struct mm_function_constant *values,
                           unsigned count)
{
   struct mm_air_function *f = mm_air_function_new(l, name);
   if (!f)
      return NULL;
   f->fc_values = rzalloc_array(f->ctx, struct air_function_constant_value, count ? count : 1);
   for (unsigned i = 0; i < count; i++) {
      f->fc_values[i].index = values[i].index;
      f->fc_values[i].name = values[i].name ? ralloc_strdup(f->ctx, values[i].name) : NULL;
      f->fc_values[i].type = values[i].type;
      memcpy(f->fc_values[i].bytes, values[i].bytes, sizeof(f->fc_values[i].bytes));
   }
   f->num_fc_values = count;
   f->specialized = true;
   /* air_function_constants_hash checks what Metal checks: every required constant set, each value's type */
   const char *err = NULL;
   if (!air_function_constants_hash(f->ctx, f->bitcode, f->size, f->entry, f->fc_values, count, f->fc_hash, &err)) {
      mm_set_error("mali-metal: not supported: function %s with %u constant values: %s", f->entry, count,
                   err ? err : "refused");
      mm_air_function_destroy(f);
      return NULL;
   }
   return f;
}

unsigned
mm_air_function_constant_count(const struct mm_air_function *f)
{
   return f->num_constants;
}

void
mm_air_function_destroy(struct mm_air_function *f)
{
   if (f)
      ralloc_free(f->ctx);
}

uint64_t
mm_air_function_type(const struct mm_air_function *f)
{
   switch (f->stage) {
   case MESA_SHADER_VERTEX:
      return 1; /* MTLFunctionTypeVertex */
   case MESA_SHADER_FRAGMENT:
      return 2;
   case MESA_SHADER_COMPUTE:
      return 3; /* MTLFunctionTypeKernel */
   default:
      return 0;
   }
}

/* ---- the disk cache ---------------------------------------------------------------------------------------- */

struct mm_cache_header {
   char magic[8];
   uint32_t version, info_size, layout_size, code_size;
   blake3_hash key;
   blake3_hash sum; /* of what follows the header */
};

void
mm_device_set_cache(struct mm_device *dev, const char *dir)
{
   dev->cache[0] = 0;
   if (!dir || !*dir)
      return;
   char path[sizeof(dev->cache)];
   if (snprintf(path, sizeof(path), "%s/mali-metal", dir) >= (int)sizeof(path))
      return;
   if (mkdir(path, 0755) != 0 && errno != EEXIST)
      return;
   memcpy(dev->cache, path, sizeof(path));
}

static void
mm_cache_path(const struct mm_device *dev, const blake3_hash key, char *out, size_t size)
{
   char hex[BLAKE3_HEX_LEN];
   _mesa_blake3_format(hex, key);
   snprintf(out, size, "%s/%s.bin", dev->cache, hex);
}

static bool
mm_cache_load(struct mm_device *dev, const blake3_hash key, struct pan_shader_info *info,
              struct pan_varying_layout *layout, struct util_dynarray *code)
{
   if (!dev->cache[0])
      return false;
   char path[600];
   mm_cache_path(dev, key, path, sizeof(path));
   FILE *f = fopen(path, "rb");
   if (!f)
      return false;
   struct mm_cache_header h;
   bool ok = fread(&h, sizeof(h), 1, f) == 1 && !memcmp(h.magic, mm_cache_magic, sizeof(h.magic)) &&
             h.version == MM_CACHE_VERSION && h.info_size == sizeof(*info) && h.layout_size == sizeof(*layout) &&
             h.code_size > 0 && h.code_size < (64u << 20) && !memcmp(h.key, key, sizeof(blake3_hash));
   void *code_bytes = ok ? malloc(h.code_size) : NULL;
   ok = ok && code_bytes && fread(info, sizeof(*info), 1, f) == 1 && fread(layout, sizeof(*layout), 1, f) == 1 &&
        fread(code_bytes, h.code_size, 1, f) == 1 && fgetc(f) == EOF;
   fclose(f);
   if (ok) {
      struct mesa_blake3 b;
      blake3_hash sum;
      _mesa_blake3_init(&b);
      _mesa_blake3_update(&b, info, sizeof(*info));
      _mesa_blake3_update(&b, layout, sizeof(*layout));
      _mesa_blake3_update(&b, code_bytes, h.code_size);
      _mesa_blake3_final(&b, sum);
      ok = !memcmp(sum, h.sum, sizeof(sum));
   }
   if (ok) {
      util_dynarray_append_array(code, uint8_t, code_bytes, h.code_size);
      dev->cache_hits++;
   } else {
      memset(info, 0, sizeof(*info));
      memset(layout, 0, sizeof(*layout));
   }
   free(code_bytes);
   return ok;
}

static void
mm_cache_store(struct mm_device *dev, const blake3_hash key, const struct pan_shader_info *info,
               const struct pan_varying_layout *layout, const struct util_dynarray *code)
{
   if (!dev->cache[0])
      return;
   struct mm_cache_header h = {
      .version = MM_CACHE_VERSION,
      .info_size = sizeof(*info),
      .layout_size = sizeof(*layout),
      .code_size = code->size,
   };
   memcpy(h.magic, mm_cache_magic, sizeof(h.magic));
   memcpy(h.key, key, sizeof(blake3_hash));
   struct mesa_blake3 b;
   _mesa_blake3_init(&b);
   _mesa_blake3_update(&b, info, sizeof(*info));
   _mesa_blake3_update(&b, layout, sizeof(*layout));
   _mesa_blake3_update(&b, code->data, code->size);
   _mesa_blake3_final(&b, h.sum);

   char path[600], tmp[640];
   mm_cache_path(dev, key, path, sizeof(path));
   snprintf(tmp, sizeof(tmp), "%s.%d.tmp", path, (int)getpid());
   FILE *f = fopen(tmp, "wb");
   if (!f)
      return;
   bool ok = fwrite(&h, sizeof(h), 1, f) == 1 && fwrite(info, sizeof(*info), 1, f) == 1 &&
             fwrite(layout, sizeof(*layout), 1, f) == 1 && fwrite(code->data, code->size, 1, f) == 1;
   ok = fclose(f) == 0 && ok;
   if (ok && rename(tmp, path) == 0)
      dev->cache_stores++;
   else
      unlink(tmp);
}

/* ---- compiling ------------------------------------------------------------------------------------------- */

static bool
lower_viewport(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   (void)data;
   unsigned offset;
   if (intr->intrinsic == nir_intrinsic_load_viewport_scale)
      offset = 0;
   else if (intr->intrinsic == nir_intrinsic_load_viewport_offset)
      offset = 16;
   else
      return false;
   b->cursor = nir_before_instr(&intr->instr);
   nir_def_replace(&intr->def, nir_load_push_constant(b, intr->def.num_components, intr->def.bit_size,
                                                      nir_imm_int(b, offset)));
   return true;
}

/* Framebuffer fetch (Metal's `[[color(n)]]`): Bifrost reads the tile buffer with LD_TILE, converting from target n's
 * format by the descriptor load_rt_conversion_pan asks for. The pipeline knows its targets' formats, so the
 * descriptor is an immediate, as Gallium's RT_CONVERSION sysval holds it (pan_blend_get_internal_desc's high word).
 * A fetch of a target the pipeline does not have is refused by name rather than read as format NONE. */
struct mm_rt_conv {
   const enum pipe_format *rt_formats;
   int missing; /* the target asked for that the pipeline lacks, -1: none */
};

static bool
lower_rt_conversion(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   struct mm_rt_conv *conv = data;
   if (intr->intrinsic != nir_intrinsic_load_rt_conversion_pan)
      return false;
   const unsigned rt = nir_intrinsic_base(intr);
   const unsigned size = nir_alu_type_get_type_size(nir_intrinsic_src_type(intr));
   if (rt >= MM_MAX_COLORS || !conv->rt_formats || conv->rt_formats[rt] == PIPE_FORMAT_NONE) {
      conv->missing = (int)rt;
      return false;
   }
   b->cursor = nir_before_instr(&intr->instr);
   const uint32_t word = (uint32_t)(GENX(pan_blend_get_internal_desc)(conv->rt_formats[rt], rt, size, false) >> 32);
   nir_def_replace(&intr->def, nir_imm_int(b, (int)word));
   return true;
}

/* What this path does not bind yet, found before the Bifrost compiler asserts on it: refused instead. Constant
 * buffers are bound (the encoder's uniform buffer table, by Metal buffer index): *ubo_mask is the ones read. */
static const char *
mm_air_unsupported(nir_shader *nir, uint32_t *ubo_mask)
{
   *ubo_mask = 0;
   if (nir->info.num_ssbos || nir->info.num_images)
      return "device buffers or images (the encoder binds constant buffers, textures and samplers)";
   if (nir->info.num_ubos > MM_MAX_BUFFERS)
      return "a constant buffer past Metal's 31";
   nir_foreach_function_impl(impl, nir) {
      nir_foreach_block(block, impl) {
         nir_foreach_instr(instr, block) {
            if (instr->type == nir_instr_type_intrinsic) {
               nir_intrinsic_instr *intr = nir_instr_as_intrinsic(instr);
               if (intr->intrinsic == nir_intrinsic_load_constant)
                  return "constant data left after its lowering to a uniform buffer";
               if (intr->intrinsic == nir_intrinsic_load_ubo) {
                  if (!nir_src_is_const(intr->src[0]))
                     return "a constant buffer chosen at run time";
                  *ubo_mask |= BITFIELD_BIT(nir_src_as_uint(intr->src[0]));
               }
            }
            if (instr->type == nir_instr_type_tex) {
               nir_tex_instr *tex = nir_instr_as_tex(instr);
               if (tex->op == nir_texop_txs || tex->op == nir_texop_query_levels ||
                   tex->op == nir_texop_texture_samples)
                  return "texture size queries (v6 sysvals)";
            }
         }
      }
   }
   return NULL;
}

bool
mm_compile_air(struct mm_device *dev, const struct mm_air_function *fn, const struct mm_air_function *vs_fn,
               const struct pan_varying_layout *vs_layout, struct pan_varying_layout *vs_layout_out,
               const enum pipe_format *rt_formats, struct mm_shader *out)
{
   const uint64_t gpu_id = dev->gpu->gpu_id;
   const mesa_shader_stage stage = fn->stage;
   if (stage != MESA_SHADER_VERTEX && stage != MESA_SHADER_FRAGMENT) {
      mm_set_error("mali-metal: not supported: %s functions in a render pipeline (%s)",
                   stage == MESA_SHADER_COMPUTE ? "kernel" : "library", fn->entry);
      return false;
   }
   if (stage == MESA_SHADER_FRAGMENT && (!vs_fn || !vs_layout)) {
      mm_set_error("mali-metal: a fragment function is compiled against its vertex function");
      return false;
   }

   /* The key: everything the binary depends on. */
   blake3_hash key;
   struct mesa_blake3 b;
   const uint32_t sizes[3] = {MM_CACHE_VERSION, sizeof(struct pan_shader_info), sizeof(struct pan_varying_layout)};
   _mesa_blake3_init(&b);
   _mesa_blake3_update(&b, "mali-metal air", 14);
   _mesa_blake3_update(&b, sizes, sizeof(sizes));
   _mesa_blake3_update(&b, &gpu_id, sizeof(gpu_id));
   _mesa_blake3_update(&b, &stage, sizeof(stage));
   _mesa_blake3_update(&b, fn->entry, strlen(fn->entry) + 1);
   _mesa_blake3_update(&b, fn->bitcode, fn->size);
   if (fn->specialized) {
      _mesa_blake3_update(&b, "specialized", 11);
      _mesa_blake3_update(&b, fn->fc_hash, sizeof(fn->fc_hash));
   } else {
      for (unsigned i = 0; i < fn->num_constants; i++) {
         _mesa_blake3_update(&b, &fn->constants[i].index, sizeof(fn->constants[i].index));
         _mesa_blake3_update(&b, &fn->constants[i].bits, sizeof(fn->constants[i].bits));
      }
   }
   if (stage == MESA_SHADER_FRAGMENT) {
      /* the targets' formats: a framebuffer fetch converts from them in the binary */
      enum pipe_format formats[MM_MAX_COLORS] = {0};
      if (rt_formats)
         memcpy(formats, rt_formats, sizeof(formats));
      _mesa_blake3_update(&b, formats, sizeof(formats));
      _mesa_blake3_update(&b, vs_layout, sizeof(*vs_layout));
      for (unsigned i = 0; i < vs_fn->info.num_varyings; i++) {
         const struct air_varying *v = &vs_fn->info.varyings[i];
         _mesa_blake3_update(&b, v->name ? v->name : "", v->name ? strlen(v->name) + 1 : 1);
         _mesa_blake3_update(&b, &v->slot, sizeof(v->slot));
      }
   }
   _mesa_blake3_final(&b, key);

   struct util_dynarray binary;
   util_dynarray_init(&binary, NULL);
   struct pan_varying_layout layout;
   memset(out, 0, sizeof(*out));
   memset(&layout, 0, sizeof(layout));

   if (!mm_cache_load(dev, key, &out->info, &layout, &binary)) {
      void *ctx = ralloc_context(NULL);
      const char *err = NULL;
      struct air_to_nir_options opts = {0};
      struct air_shader_info info;
      nir_shader *nir;
      if (fn->specialized) {
         nir = air_to_nir_specialized(ctx, fn->bitcode, fn->size, fn->entry, &opts, mm_air_nir_options(stage), &info,
                                      fn->fc_values, fn->num_fc_values, &err);
      } else {
         opts.constants = fn->constants;
         opts.num_constants = fn->num_constants;
         nir = air_to_nir(ctx, fn->bitcode, fn->size, fn->entry, &opts, mm_air_nir_options(stage), &info, &err);
      }
      if (!nir) {
         mm_set_error("mali-metal: not supported: function %s: %s", fn->entry, err ? err : "untranslatable");
         goto fail_ctx;
      }

      if (stage == MESA_SHADER_VERTEX) {
         /* NIR base = Metal attribute index: the encoder's ATTRIBUTE record n is the vertex descriptor's n. */
         nir_foreach_shader_in_variable(var, nir)
            var->data.driver_location = var->data.location - VERT_ATTRIB_GENERIC0;
      } else {
         /* Fragment inputs take the slots of the vertex outputs of the same name. */
         unsigned from[64], to[64], n = 0;
         for (unsigned i = 0; i < info.num_varyings && n < 64; i++) {
            const struct air_varying *v = &info.varyings[i];
            unsigned j = 0;
            while (j < vs_fn->info.num_varyings &&
                   (!v->name || !vs_fn->info.varyings[j].name || strcmp(v->name, vs_fn->info.varyings[j].name)))
               j++;
            if (j == vs_fn->info.num_varyings) {
               mm_set_error("mali-metal: the fragment function %s reads %s, which the vertex function %s does not "
                            "write",
                            fn->entry, v->name ? v->name : "(unnamed)", vs_fn->entry);
               goto fail_ctx;
            }
            from[n] = v->slot;
            to[n++] = vs_fn->info.varyings[j].slot;
         }
         nir_foreach_shader_in_variable(var, nir) {
            for (unsigned i = 0; i < n; i++) {
               if (var->data.location == (int)from[i]) {
                  var->data.location = to[i];
                  break;
               }
            }
         }
      }

      air_lower_panfrost_nir(nir);
      /* Constant data (a module's constant arrays): one more uniform buffer, past the function's own, which the
       * encoder binds to the blob kept with the binary. */
      const int const_ubo = air_lower_constant_data_to_ubo(nir, &info);
      uint32_t ubo_mask;
      const char *unsupported = mm_air_unsupported(nir, &ubo_mask);
      if (unsupported) {
         mm_set_error("mali-metal: not supported: function %s: %s", fn->entry, unsupported);
         goto fail_ctx;
      }

      struct pan_compile_inputs inputs = {
         .gpu_id = gpu_id,
         .no_idvs = true, /* as the built-in shaders: a VERTEX job and a TILER job */
      };
      pan_preprocess_nir(nir, gpu_id);
      if (stage == MESA_SHADER_VERTEX) {
         pan_varying_collect_formats(&layout, nir, gpu_id, false, false);
         pan_build_varying_layout_compact(&layout, nir, gpu_id);
         inputs.varying_layout = &layout;
         inputs.fau.reserved = MM_VS_FAU_WORDS;
      } else {
         inputs.varying_layout = vs_layout;
      }
      pan_postprocess_nir(nir, &inputs, &out->info);
      if (stage == MESA_SHADER_VERTEX)
         NIR_PASS(_, nir, nir_shader_intrinsics_pass, lower_viewport, nir_metadata_control_flow, NULL);
      if (stage == MESA_SHADER_FRAGMENT) {
         struct mm_rt_conv conv = {.rt_formats = rt_formats, .missing = -1};
         NIR_PASS(_, nir, nir_shader_intrinsics_pass, lower_rt_conversion, nir_metadata_control_flow, &conv);
         if (conv.missing >= 0) {
            mm_set_error("mali-metal: not supported: function %s reads colour attachment %d ([[color(%d)]]), which "
                         "the pipeline does not have", fn->entry, conv.missing, conv.missing);
            goto fail_ctx;
         }
      }
      pan_shader_compile(nir, &inputs, &binary, &out->info);
      out->info.ubo_mask = ubo_mask; /* the compiler's is every UBO when it pushes none: the encoder binds these */
      if (binary.size == 0) {
         mm_set_error("mali-metal: the Bifrost compiler gave no code for %s", fn->entry);
         goto fail_ctx;
      }
      /* The binary's trailer, cached with it: the constant data, its size and its uniform buffer (-1: none). */
      const uint32_t csize = const_ubo >= 0 ? info.constant_data_size : 0;
      const int32_t cubo = csize ? const_ubo : -1;
      if (csize)
         util_dynarray_append_array(&binary, uint8_t, info.constant_data, csize);
      util_dynarray_append(&binary, csize);
      util_dynarray_append(&binary, cubo);
      ralloc_free(ctx);
      mm_cache_store(dev, key, &out->info, &layout, &binary);
      dev->air_compiles++;
      goto compiled;
   fail_ctx:
      ralloc_free(ctx);
      goto fail;
   }
compiled:
   if (stage == MESA_SHADER_VERTEX && vs_layout_out)
      *vs_layout_out = layout;
   uint32_t csize;
   int32_t cubo;
   if (binary.size < 8)
      goto fail;
   memcpy(&csize, (const uint8_t *)binary.data + binary.size - 8, 4);
   memcpy(&cubo, (const uint8_t *)binary.data + binary.size - 4, 4);
   if (csize > binary.size - 8 || (csize && (cubo < 0 || cubo >= (int32_t)out->info.ubo_count))) {
      mm_set_error("mali-metal: the binary of %s has a broken constant-data trailer", fn->entry);
      goto fail;
   }
   const uint32_t code_size = binary.size - 8 - csize;
   out->const_ubo = csize ? cubo : -1;
   out->const_size = csize;
   if (csize) {
      struct pan_ptr cd = pan_pool_alloc_aligned(&dev->state.base, ALIGN_POT(csize, 16), 16);
      if (!cd.cpu)
         goto fail;
      memset(cd.cpu, 0, ALIGN_POT(csize, 16));
      memcpy(cd.cpu, (const uint8_t *)binary.data + code_size, csize);
      out->const_data = cd.gpu;
   }
   struct pan_ptr code = pan_pool_alloc_aligned(&dev->code.base, code_size, 128);
   if (!code.cpu)
      goto fail;
   memcpy(code.cpu, binary.data, code_size);
   out->code = code.gpu;
   out->code_size = code_size;
   util_dynarray_fini(&binary);
   pan_pack(&out->rsd, RENDERER_STATE, cfg) {
      pan_shader_prepare_rsd(&out->info, out->code, &cfg);
   }
   return true;
fail:
   util_dynarray_fini(&binary);
   return false;
}
