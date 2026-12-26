/*
 * Copyright © 2026 Darwin on redwood contributors
 * SPDX-License-Identifier: MIT
 */

/* A LOCAL THAT HOLDS A POINTER, KEPT AS A SLOT: a tree of values the translator keeps for itself (air_private.h, AIR_PTR_SLOT), and
 * how a byte offset and a type find their place in it. Where that is not enough the shader is translated again with such locals in
 * memory (air_locals.c). */

#include "air_private.h"

#include "nir_builder.h"

unsigned
air_slot_new(struct air_ctx *c, const struct air_type *type, const struct air_value *init)
{
   c->slots = reralloc(c->mem_ctx, c->slots, struct air_slot, c->num_slots + 1);
   c->slots[c->num_slots] = (struct air_slot) { .type = type, .init = init };
   return c->num_slots++;
}

/* The value at byte offset 0 of a slot, for a load that wants `want`.
 *
 * Offset 0 of a struct or an array is offset 0 of its first element, and again
 * of that element's first element, so descending is the whole of the
 * arithmetic -- but only while the caller is asking for something that is not
 * itself the aggregate. A load of the aggregate gets the aggregate.
 */
struct air_val *
air_slot_at_zero(struct air_val *v, const struct air_type *want)
{
   bool want_agg = want && (want->kind == AIR_TYPE_STRUCT ||
                            want->kind == AIR_TYPE_ARRAY);
   while (!want_agg && v && v->kind == AIR_VAL_AGG && v->num_elems)
      v = v->elems[0];
   return v;
}

/* A pointer that IS a slot's base: class SLOT and offset zero. A slot holds a
 * tree of values and not bytes, so an offset into one is not something to
 * resolve -- `gep_into` may well have produced one (a getelementptr past the
 * first member), and the honest answer to that is the refusal at the load.
 */
bool
air_slot_base(struct air_ctx *c, const struct air_val *v, unsigned *index)
{
   if (!v || v->kind != AIR_VAL_PTR || v->ptr.class != AIR_PTR_SLOT)
      return false;
   if (v->ptr.offset &&
       (!nir_src_is_const(nir_src_for_ssa(v->ptr.offset)) ||
        nir_src_as_uint(nir_src_for_ssa(v->ptr.offset)) != 0))
      return false;
   if (v->ptr.binding >= c->num_slots)
      return false;
   *index = v->ptr.binding;
   return true;
}

/* A pointer into a slot at a byte offset the translator knows: class SLOT, a
 * binding in range, and an offset that is constant or absent.
 */
bool
air_slot_at_const(struct air_ctx *c, const struct air_val *v, unsigned *index,
              uint64_t *off)
{
   if (!v || v->kind != AIR_VAL_PTR || v->ptr.class != AIR_PTR_SLOT)
      return false;
   if (v->ptr.binding >= c->num_slots)
      return false;
   if (v->ptr.offset) {
      if (!nir_src_is_const(nir_src_for_ssa(v->ptr.offset)))
         return false;
      *off = nir_src_as_uint(nir_src_for_ssa(v->ptr.offset));
   } else {
      *off = 0;
   }
   *index = v->ptr.binding;
   return true;
}

/* THE CELL OF A SLOT'S TREE THAT A BYTE OFFSET AND A TYPE NAME TOGETHER.
 *
 * A slot holds a whole air_val because a pointer in this frontend is a
 * resolution and not bytes (air_private.h, AIR_PTR_SLOT), and until now only
 * offset zero could reach one: a `getelementptr` past the first member
 * produced a byte offset, and a tree of values has no bytes for it to mean.
 * That is still true of a byte offset ALONE, and it is why this takes a type
 * as well. Offset 4 of `{ {ptr}, {ptr}, ptr, <2 x float> }` is the second
 * member, the second member's first member, and nothing else -- but only
 * because the store says it is storing a pointer. The same offset with
 * `<2 x float>` would land nowhere and this returns NULL.
 *
 * So the rule is: descend while the type at hand is not the type asked for,
 * taking at each level the one member or element whose byte range contains the
 * remaining offset, and refuse unless the descent ends exactly on the asked
 * type at offset zero. Types are interned per module, so `==` is the whole
 * comparison. A partial overlap -- half of a pointer, two members at once --
 * never matches and is refused by name at the caller, which is the behaviour
 * this replaces and not a behaviour it adds.
 *
 * What the four `disparity_refinement_*` of CIPortraitBlurStitchableV3 look
 * like, which is what this exists for: CoreImage hands a stitched function a
 * `coreimage::Sampler` flattened into four arguments, and the function's first
 * act is to `alloca` the struct back and store each argument into its field.
 * Three of those fields are a texture, a sampler and a constant buffer -- the
 * things a slot exists to hold -- and the fourth is a float2, which a slot can
 * hold too and could not reach.
 *
 * Levels that nothing has written yet are made here rather than refused, for
 * the reason agg_slot gives: an aggregate whose every field is NONE *is* the
 * undef of that type, so building one changes no value.
 */
/* the type an alloca gives is made by the reader and not the module's own `ptr` */
static bool
same_cell_type(const struct air_type *a, const struct air_type *b)
{
   return a == b || (a && b && a->kind == AIR_TYPE_POINTER && b->kind == AIR_TYPE_POINTER && a->addrspace == b->addrspace);
}

struct air_val **
air_slot_cell(struct air_ctx *c, unsigned s, uint64_t off, const struct air_type *want)
{
   struct air_val **cell = &c->slots[s].val;
   const struct air_type *t = c->slots[s].type;

   /* A struct nested 32 deep is not a thing Metal's compiler emits; the bound
    * is here so that a cyclic or malformed type cannot spin.
    */
   for (unsigned depth = 0; depth < 32; depth++) {
      if (t && same_cell_type(t, want) && off == 0)
         return cell;
      if (!t)
         return NULL;

      unsigned index, count;
      const struct air_type *et;
      if (t->kind == AIR_TYPE_STRUCT) {
         count = t->num_members;
         index = count;
         uint64_t base = 0;
         for (unsigned i = 0; i < count; i++) {
            uint64_t mo = air_struct_member_offset(c->m, t, i);
            uint64_t ms = air_type_alloc_size(c->m, t->members[i]);
            if (off >= mo && off < mo + ms) {
               index = i;
               base = mo;
               break;
            }
         }
         if (index == count)
            return NULL;
         et = t->members[index];
         off -= base;
      } else if (t->kind == AIR_TYPE_ARRAY) {
         uint64_t es = air_type_alloc_size(c->m, t->elem);
         if (!es || off / es >= t->count)
            return NULL;
         count = t->count > UINT_MAX ? UINT_MAX : (unsigned)t->count;
         index = (unsigned)(off / es);
         et = t->elem;
         off -= (uint64_t)index * es;
      } else {
         return NULL;      /* a scalar, a vector or a pointer: no further in */
      }

      if (!*cell)
         *cell = air_val_agg(c, count);
      if (!*cell || (*cell)->kind != AIR_VAL_AGG || index >= (*cell)->num_elems)
         return NULL;
      cell = &(*cell)->elems[index];
      t = et;
   }
   return NULL;
}

/* What a slot has at an offset only known when the shader runs: one of an array of textures the application gave by value (the App
 * Store's chicletFragment has sixteen). Every place the type fits is looked at, and the one the offset names chosen. NULL: there
 * is none, or it is no such pointer. */
struct air_val *
air_slot_at_choice(struct air_ctx *c, const struct air_val *p, const struct air_type *want)
{
   struct air_val *v = NULL;
   if (p->kind != AIR_VAL_PTR || p->ptr.class != AIR_PTR_SLOT || p->ptr.binding >= c->num_slots || !p->ptr.offset ||
       nir_src_is_const(nir_src_for_ssa(p->ptr.offset)))
      return NULL;
   const uint64_t step = air_type_alloc_size(c->m, want), end = air_type_alloc_size(c->m, c->slots[p->ptr.binding].type);
   if (!step || end / step > SLOT_CHOICES_MOST)
      return NULL;
   for (uint64_t at = 0; at < end; at += step) {
      struct air_val **cell = air_slot_cell(c, p->ptr.binding, at, want);
      if (!cell || !*cell || (*cell)->kind == AIR_VAL_NONE)
         continue;
      v = v ? air_choose(c, nir_ieq_imm(&c->b, p->ptr.offset, at), *cell, v) : *cell;
      if (!v)
         return NULL;
   }
   return v;
}

/* Is what the slot holds written over by another block than wrote it? Then what comes after the two is not decided here. */
void
air_slot_written(struct air_ctx *c, struct air_slot *slot, bool over)
{
   nir_block *here = nir_cursor_current_block(c->b.cursor);
   if (over && slot->block != here)
      c->locals->crossed = true;
   if (!slot->written)
      slot->block = here;
   else if (slot->block != here)
      slot->block = NULL;
   slot->written = true;
}
