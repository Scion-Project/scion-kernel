/* SPDX-License-Identifier: MIT */
/* A Metal library and its functions, as a back end's compiler reads them. */
#ifndef NM_AIR_FUNCTION_H
#define NM_AIR_FUNCTION_H

#include "mm_shader.h"

#include "nir_air.h"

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
   bool visible; /* MM_VISIBLE: a visible function, held only (stage MESA_SHADER_NONE, no interface) */
   bool reads_position; /* a fragment function that reads its [[position]] (mm_air_lower_position) */
   uint8_t fc_hash[32];
};

/* How the back end's compiler wants NIR made for it: the interface of a function is read with these too */
const struct nir_shader_compiler_options *mm_air_nir_options(mesa_shader_stage stage);

#endif /* NM_AIR_FUNCTION_H */
