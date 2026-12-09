/*
 * Copyright © 2026 The Scion authors
 * SPDX-License-Identifier: MIT
 */

#include "nir_air.h"

#include "compiler/glsl_types.h"
#include "compiler/nir/nir.h"
#include "compiler/nir/nir_builder.h"

static unsigned
air_glsl_type_size(const struct glsl_type *type, bool bindless)
{
   (void)bindless;
   return glsl_count_attribute_slots(type, false);
}

static bool
widen_half_image_store(nir_builder *b, nir_intrinsic_instr *intr, void *data)
{
   (void)data;
   if (intr->intrinsic != nir_intrinsic_image_store)
      return false;

   /* Bifrost's pan_nir_lower_image() asserts 32-bit image store source data
    * and relies on conversion descriptors to narrow in ST_CVT hardware.
    */
   nir_alu_type orig = nir_intrinsic_src_type(intr);
   if (nir_alu_type_get_type_size(orig) == 32)
      return false;

   b->cursor = nir_before_instr(&intr->instr);
   nir_alu_type base = nir_alu_type_get_base_type(orig);
   nir_def *val = nir_convert_to_bit_size(b, intr->src[3].ssa, base, 32);
   nir_src_rewrite(&intr->src[3], val);
   nir_intrinsic_set_src_type(intr, (nir_alu_type)(base | 32));
   return true;
}

void
air_lower_panfrost_nir(nir_shader *nir)
{
   nir_lower_constant_to_temp(nir);
   NIR_PASS(_, nir, nir_lower_global_vars_to_local);
   NIR_PASS(_, nir, nir_split_var_copies);
   NIR_PASS(_, nir, nir_lower_var_copies);
   NIR_PASS(_, nir, nir_lower_system_values);

   if (nir->info.stage == MESA_SHADER_COMPUTE) {
      nir_lower_compute_system_values_options cs_opts = {
         .shuffle_local_ids_for_quad_derivatives = true,
      };
      NIR_PASS(_, nir, nir_lower_compute_system_values, &cs_opts);
   }

   if (nir->info.stage == MESA_SHADER_VERTEX) {
      nir_assign_io_var_locations(nir, nir_var_shader_out);
   } else if (nir->info.stage == MESA_SHADER_FRAGMENT) {
      nir_assign_io_var_locations(nir, nir_var_shader_in);
      nir_assign_io_var_locations(nir, nir_var_shader_out);
   }

   NIR_PASS(_, nir, nir_lower_indirect_derefs_to_if_else_trees,
            nir_var_shader_in | nir_var_shader_out, UINT32_MAX);
   NIR_PASS(_, nir, nir_lower_io, nir_var_shader_in | nir_var_shader_out,
            air_glsl_type_size, nir_lower_io_use_interpolated_input_intrinsics);
   NIR_PASS(_, nir, nir_opt_constant_folding);
   NIR_PASS(_, nir, nir_shader_intrinsics_pass, widen_half_image_store,
            nir_metadata_control_flow, NULL);
   nir_shader_gather_info(nir, nir_shader_get_entrypoint(nir));
}
