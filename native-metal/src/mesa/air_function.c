/* SPDX-License-Identifier: MIT */
/* A library's AIR (the LLVM bitcode in a .metallib, or bare) through the AIR front end (tools/mesa/air): its functions,
 * what each binds, and the values its function constants are given. */
#include <string.h>

#include "mesa/air_function.h"
#include "mm_log.h"
#include "mm_pass.h"

#include "nir.h"
#include "util/half_float.h"
#include "util/ralloc.h"

unsigned
mm_air_function_bindings(const struct mm_air_function *fn, struct mm_air_binding *out, unsigned max)
{
   unsigned n = 0;
   for (unsigned i = 0; fn && i < fn->info.num_resources && n < max; i++) {
      const struct air_resource *r = &fn->info.resources[i];
      if (r->argbuf_set != ~0u)
         continue; /* what an argument buffer names has no index of Metal's */
      struct mm_air_binding b = {.index = r->index, .size = r->size, .air_kind = r->kind, .type_name = r->type_name};
      switch (r->kind) {
      case AIR_RESOURCE_CONSTANT_BUFFER:
      case AIR_RESOURCE_DEVICE_BUFFER:
         b.kind = 0;
         break;
      case AIR_RESOURCE_TEXTURE:
         b.kind = 1;
         b.one_d = r->type_name && strstr(r->type_name, "texture1d");
         break;
      case AIR_RESOURCE_SAMPLER:
         if (r->inline_sampler)
            continue; /* the function's own (constexpr) sampler */
         b.kind = 2;
         break;
      default:
         continue;
      }
      out[n++] = b;
   }
   return n;
}

/* A `constexpr sampler` is a module global holding a state word (air_decode_sampler_state); the translator gives it
 * the sampler index past the API's. Its fields into MTLSamplerDescriptor's values, as air_metal.c's
 * sampler_state_from_air: the word's compare_func is NOT MTLCompareFunction's order (its default, 8, is never). */
bool
mm_air_function_samplers(const struct mm_air_function *fn, uint32_t *api, uint32_t *own,
                         struct mm_own_sampler states[MM_MAX_SAMPLERS])
{
   static const uint32_t address[] = {
      [AIR_SAMPLER_CLAMP_TO_ZERO] = 4,   /* MTLSamplerAddressModeClampToZero */
      [AIR_SAMPLER_CLAMP_TO_EDGE] = 0,   /* ClampToEdge */
      [AIR_SAMPLER_REPEAT] = 2,          /* Repeat */
      [AIR_SAMPLER_MIRRORED_REPEAT] = 3, /* MirrorRepeat */
      [AIR_SAMPLER_CLAMP_TO_BORDER] = 5, /* ClampToBorderColor */
   };
   static const uint32_t compare[] = {0, 1, 3, 4, 6, 2, 5, 7, 0}; /* none, less, ..., always, never */
   *api = *own = 0;
   for (unsigned i = 0; fn && i < fn->info.num_resources; i++) {
      const struct air_resource *r = &fn->info.resources[i];
      if (r->kind != AIR_RESOURCE_SAMPLER || r->argbuf_set != ~0u)
         continue; /* (one out of an argument buffer: mm_argbuf.h) */
      if (r->index >= MM_MAX_SAMPLERS) {
         mm_set_error(MM_DRIVER ": not supported: sampler %u of %s (0..%u)", r->index, fn->entry, MM_MAX_SAMPLERS - 1);
         return false;
      }
      if (!r->inline_sampler) {
         *api |= 1u << r->index;
         continue;
      }
      const struct air_sampler_state *a = &r->sampler;
      bool ok = a->mag_filter <= AIR_SAMPLER_LINEAR && a->min_filter <= AIR_SAMPLER_LINEAR &&
                a->mip_filter <= AIR_SAMPLER_MIP_LINEAR && a->compare_func < ARRAY_SIZE(compare) &&
                a->border_color <= 2;
      for (unsigned c = 0; c < 3; c++)
         ok = ok && a->address[c] < ARRAY_SIZE(address);
      if (!ok) {
         mm_set_error(MM_DRIVER ": not supported: %s's own sampler %u (filters %u/%u/%u, address %u/%u/%u, compare %u, "
                      "border %u)", fn->entry, r->index, a->min_filter, a->mag_filter, a->mip_filter, a->address[0],
                      a->address[1], a->address[2], a->compare_func, a->border_color);
         return false;
      }
      *own |= 1u << r->index;
      states[r->index] = (struct mm_own_sampler){
         .min_filter = a->min_filter, .mag_filter = a->mag_filter, .mip_filter = a->mip_filter,
         .address = {address[a->address[0]], address[a->address[1]], address[a->address[2]]},
         .compare = compare[a->compare_func], .max_anisotropy = a->max_anisotropy ? a->max_anisotropy : 1,
         .border_color = a->border_color, .lod_min = _mesa_half_to_float(a->lod_min),
         .lod_max = _mesa_half_to_float(a->lod_max), .normalized = !a->pixel_coord,
      };
   }
   return true;
}

struct mm_air_library *
mm_air_library_new(const void *bytes, size_t size, bool bare_air)
{
   if (!bytes || !size) {
      mm_set_error(MM_DRIVER ": an empty library");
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
      struct air_to_nir_options opts = {.interface_only = true, .interface_inline_samplers = true};
      if (!air_to_nir(ctx, copy, size, NULL, &opts, mm_air_nir_options(MESA_SHADER_FRAGMENT), &info, &err)) {
         /* MM_VISIBLE: a module of one visible function is a library of that function (mm_air_function_new) */
         const char *serr = NULL;
         memset(&info, 0, sizeof(info));
         if (mm_switch_visible() && air_module_stage(ctx, copy, size, NULL, &serr) == MESA_SHADER_NONE)
            info.entry_point = air_module_entry_point(ctx, copy, size);
         if (!info.entry_point) {
            mm_set_error(MM_DRIVER ": not supported: AIR module: %s", err ? err : "unreadable");
            ralloc_free(ctx);
            return NULL;
         }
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
      mm_set_error(MM_DRIVER ": not supported: metallib: %s", err ? err : "unreadable");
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
      mm_set_error(MM_DRIVER ": no function \"%s\" in the library", name ? name : "(null)");
      return NULL;
   }
   void *ctx = ralloc_context(NULL);
   struct mm_air_function *f = rzalloc(ctx, struct mm_air_function);
   f->ctx = ctx;
   f->bitcode = ralloc_memdup(ctx, l->bitcode[i], l->size[i]); /* a function outlives its library */
   f->size = l->size[i];
   f->entry = ralloc_strdup(ctx, l->names[i]);
   const char *err = NULL;
   struct air_to_nir_options opts = {.interface_only = true, .interface_inline_samplers = true};
   nir_shader *iface =
      air_to_nir(ctx, f->bitcode, f->size, f->entry, &opts, mm_air_nir_options(MESA_SHADER_FRAGMENT), &f->info, &err);
   if (!iface) {
      /* MM_VISIBLE: a visible function ([[visible]], [[stitchable]]: no stage, no interface) is one to hold, as
       * Metal's MTLFunctionTypeVisible is: what a library hands out and a stitched library names. No pipeline is
       * made of one (each refuses by the stage); a stitched kernel is a module of its own, which holds their code. */
      const char *serr = NULL;
      if (mm_switch_visible() && air_module_stage(ctx, f->bitcode, f->size, NULL, &serr) == MESA_SHADER_NONE) {
         memset(&f->info, 0, sizeof(f->info));
         f->info.stage = MESA_SHADER_NONE;
         f->stage = MESA_SHADER_NONE;
         f->visible = true;
         return f;
      }
      mm_set_error(MM_DRIVER ": not supported: function %s: %s", f->entry, err ? err : "unreadable");
      ralloc_free(ctx);
      return NULL;
   }
   f->stage = f->info.stage;
   f->reads_position =
      f->stage == MESA_SHADER_FRAGMENT && BITSET_TEST(iface->info.system_values_read, SYSTEM_VALUE_FRAG_COORD);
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
      mm_set_error(MM_DRIVER ": not supported: function %s with %u constant values: %s", f->entry, count,
                   err ? err : "refused");
      mm_air_function_destroy(f);
      return NULL;
   }
   /* The interface is the one these values give: a varying, a target or a resource under a predicate is there or
    * not by them (mm_air_function_new's is read with every constant at zero), and a pipeline links by it. */
   struct air_to_nir_options opts = {.interface_only = true, .interface_inline_samplers = true};
   struct air_shader_info info;
   if (!f->visible && !air_to_nir_specialized(f->ctx, f->bitcode, f->size, f->entry, &opts,
                                              mm_air_nir_options(MESA_SHADER_FRAGMENT), &info, f->fc_values, count,
                                              &err)) {
      mm_set_error(MM_DRIVER ": not supported: function %s with %u constant values: %s", f->entry, count,
                   err ? err : "refused");
      mm_air_function_destroy(f);
      return NULL;
   }
   if (!f->visible)
      f->info = info;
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

const char *
mm_air_function_name(const struct mm_air_function *f)
{
   return f && f->entry ? f->entry : "?";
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
      return f->visible ? 5 /* MTLFunctionTypeVisible */ : 0;
   }
}
