/* SPDX-License-Identifier: MIT */
#include "mesa/air_translate.h"

#include <string.h>

#include "mm_driver.h"
#include "mm_log.h"

#include "nir.h"
#include "util/ralloc.h"

/* The slots of varyings there are in NIR's 64-bit masks */
#define MM_MAX_VARYINGS 64

void
mm_air_hash(struct mesa_blake3 *b, const struct mm_air_function *fn)
{
   _mesa_blake3_update(b, fn->entry, strlen(fn->entry) + 1);
   _mesa_blake3_update(b, fn->bitcode, fn->size);
   if (fn->specialized) {
      _mesa_blake3_update(b, "specialized", 11);
      _mesa_blake3_update(b, fn->fc_hash, sizeof(fn->fc_hash));
      return;
   }
   for (unsigned i = 0; i < fn->num_constants; i++) {
      _mesa_blake3_update(b, &fn->constants[i].index, sizeof(fn->constants[i].index));
      _mesa_blake3_update(b, &fn->constants[i].bits, sizeof(fn->constants[i].bits));
   }
}

void
mm_air_hash_linked(struct mesa_blake3 *b, const struct mm_air_function *const *linked, unsigned count)
{
   for (unsigned i = 0; i < count; i++) {
      _mesa_blake3_update(b, "linked", 6);
      _mesa_blake3_update(b, linked[i]->entry, strlen(linked[i]->entry) + 1);
      _mesa_blake3_update(b, linked[i]->bitcode, linked[i]->size);
   }
}

void
mm_air_hash_outputs(struct mesa_blake3 *b, const struct mm_air_function *vertex)
{
   for (unsigned i = 0; i < vertex->info.num_varyings; i++) {
      const struct air_varying *v = &vertex->info.varyings[i];
      _mesa_blake3_update(b, v->name ? v->name : "", v->name ? strlen(v->name) + 1 : 1);
      _mesa_blake3_update(b, &v->slot, sizeof(v->slot));
   }
}

nir_shader *
mm_air_translate(void *ctx, const struct mm_air_function *fn, const struct mm_air_function *const *linked, unsigned count,
                 struct air_shader_info *info)
{
   /* fold_through_scratch: a compiler turns scratch back into values anyway; doing it inside the function-constant
    * folding lets a flag that went through a stack struct fold its branches before the dead ones are optimised
    * (QuartzCore's fixed_frag: about 1.9 s a pipeline to about 1.1 s on an x86 host, with Bifrost's compiler) */
   struct air_to_nir_options opts = {.fold_through_scratch = true, .image_levels = true, .max_textures = MM_MAX_TEXTURES};
   struct air_stitch_function *lf = count ? rzalloc_array(ctx, struct air_stitch_function, count) : NULL;
   for (unsigned i = 0; i < count; i++)
      lf[i] = (struct air_stitch_function){.name = linked[i]->entry, .bitcode = linked[i]->bitcode, .size = linked[i]->size};
   opts.linked_functions = lf;
   opts.num_linked_functions = count;
   const nir_shader_compiler_options *compiler = mm_air_nir_options(fn->stage);
   const char *err = NULL;
   nir_shader *nir;
   if (fn->specialized) {
      nir = air_to_nir_specialized(ctx, fn->bitcode, fn->size, fn->entry, &opts, compiler, info, fn->fc_values,
                                   fn->num_fc_values, &err);
   } else {
      opts.constants = fn->constants;
      opts.num_constants = fn->num_constants;
      nir = air_to_nir(ctx, fn->bitcode, fn->size, fn->entry, &opts, compiler, info, &err);
   }
   if (!nir)
      mm_set_error(MM_DRIVER ": not supported: function %s: %s", fn->entry, err ? err : "untranslatable");
   return nir;
}

void
mm_air_number_attributes(nir_shader *nir)
{
   nir_foreach_shader_in_variable(var, nir)
      var->data.driver_location = var->data.location - VERT_ATTRIB_GENERIC0;
}

static int
mm_air_output_slot(const struct mm_air_function *vertex, const char *name)
{
   for (unsigned i = 0; name && i < vertex->info.num_varyings; i++) {
      const struct air_varying *v = &vertex->info.varyings[i];
      if (v->name && !strcmp(name, v->name))
         return (int)v->slot;
   }
   return -1;
}

bool
mm_air_link_inputs(nir_shader *nir, const struct mm_air_function *fragment, const struct air_shader_info *info,
                   const struct mm_air_function *vertex)
{
   int from[MM_MAX_VARYINGS], to[MM_MAX_VARYINGS];
   const unsigned count = info->num_varyings < MM_MAX_VARYINGS ? info->num_varyings : MM_MAX_VARYINGS;
   for (unsigned i = 0; i < count; i++) {
      const struct air_varying *v = &info->varyings[i];
      from[i] = (int)v->slot;
      to[i] = mm_air_output_slot(vertex, v->name);
      if (to[i] < 0) {
         mm_set_error(MM_DRIVER ": the fragment function %s reads %s, which the vertex function %s does not write",
                      fragment->entry, v->name ? v->name : "(unnamed)", vertex->entry);
         return false;
      }
   }
   nir_foreach_shader_in_variable(var, nir) {
      for (unsigned i = 0; i < count; i++) {
         if (var->data.location == from[i]) {
            var->data.location = to[i];
            break;
         }
      }
   }
   return true;
}
