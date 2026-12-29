/*
 * Copyright © 2026 Darwin on redwood contributors
 * SPDX-License-Identifier: MIT
 */

/* A VALUE THAT COMES FROM MORE THAN ONE PLACE, kept in NIR's registers: written at the end of each way to it, and read where they meet. */

#include "air_private.h"

#include "nir_builder.h"

/* A STRUCT or an ARRAY: a phi of one (RenderBox's filter_blur_fragment and resolve_sample_fragment carry a struct of
 * colour accumulators round a loop), or what a call of one of several functions returns (air_call_pointer). An
 * aggregate is a tree of values in this translator, never one NIR value, so this is a tree of registers: one per
 * member that is a number (a scalar or a vector), each stored at the end of every way there and loaded where they
 * meet. A member that is a pointer has no bits to put in a register and is refused, as a phi of pointers between
 * places would be. */
#define AIR_REGS_MAX_LEAVES 256

struct air_val *
air_regs_new(struct air_ctx *c, nir_builder *entry, const struct air_type *t, unsigned *leaves)
{
   if (t->kind == AIR_TYPE_STRUCT || t->kind == AIR_TYPE_ARRAY) {
      const unsigned n = t->kind == AIR_TYPE_STRUCT ? t->num_members : (unsigned)t->count;
      if (t->kind == AIR_TYPE_ARRAY && t->count > AIR_REGS_MAX_LEAVES)
         return air_error(c, "instruction: a phi of an array of %llu elements", (unsigned long long)t->count), NULL;
      struct air_val *v = air_val_agg(c, n);
      for (unsigned i = 0; i < n; i++) {
         v->elems[i] = air_regs_new(c, entry, t->kind == AIR_TYPE_STRUCT ? t->members[i] : t->elem, leaves);
         if (!v->elems[i])
            return NULL;
      }
      return v;
   }
   const struct air_type *s = t->kind == AIR_TYPE_VECTOR ? t->elem : t;
   if (!s || (s->kind != AIR_TYPE_INT && s->kind != AIR_TYPE_FLOAT && s->kind != AIR_TYPE_HALF &&
              s->kind != AIR_TYPE_DOUBLE))
      return air_error(c, "instruction: a phi of a struct with a member that is not a number (type kind %u), "
                          "which no register can carry", (unsigned)s->kind),
             NULL;
   if (++*leaves > AIR_REGS_MAX_LEAVES)
      return air_error(c, "instruction: a phi of a struct of more than %u numbers", AIR_REGS_MAX_LEAVES), NULL;
   return air_val_ssa(c, nir_decl_reg(entry, air_nir_components(t), air_narrow_bits(c, t), 0));
}

struct air_val *
air_regs_load(struct air_ctx *c, const struct air_val *regs)
{
   if (regs->kind != AIR_VAL_AGG)
      return air_val_ssa(c, nir_load_reg(&c->b, regs->def));
   struct air_val *v = air_val_agg(c, regs->num_elems);
   for (unsigned i = 0; i < regs->num_elems; i++)
      v->elems[i] = air_regs_load(c, regs->elems[i]);
   return v;
}

/* one edge's operand into the registers; a member the operand leaves undef is not stored */
bool
air_regs_store(struct air_ctx *c, const struct air_val *regs, const struct air_val *v)
{
   if (!v || v->kind == AIR_VAL_NONE)
      return true;
   if (regs->kind == AIR_VAL_AGG) {
      if (v->kind != AIR_VAL_AGG || v->num_elems != regs->num_elems)
         return air_error(c, "instruction: a phi of a struct whose operand is not a struct of its shape");
      for (unsigned i = 0; i < regs->num_elems; i++)
         if (!air_regs_store(c, regs->elems[i], v->elems[i]))
            return false;
      return true;
   }
   const nir_intrinsic_instr *decl = nir_reg_get_decl(regs->def);
   const unsigned comps = nir_intrinsic_num_components(decl), bits = nir_intrinsic_bit_size(decl);
   if (v->kind != AIR_VAL_SSA || v->def->num_components != comps || v->def->bit_size != bits)
      return air_error(c, "instruction: a phi of a struct whose member arrives as something other than its number");
   nir_store_reg(&c->b, v->def, regs->def);
   return true;
}
