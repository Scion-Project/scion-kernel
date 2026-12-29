/*
 * Copyright © 2026 Darwin on redwood contributors
 * SPDX-License-Identifier: MIT
 */

/* A pointer CHOSEN while the shader runs: `select` between two of them. A pointer in this frontend is a binding and an offset, so
 * the choice is kept as the two and the condition, and what is done through it is done through both.
 *
 * But a texture or a sampler has no bytes to be offset by, and is a number in a table: a chosen one is a number that is chosen.
 * It is what its `offset` counts, on from `binding`, and what NIR calls a texture_offset. So a chosen texture is one pointer like
 * any other, which a phi or a call can carry, and not both of them looked at. */

#include "air_private.h"

#include "nir_builder.h"

struct air_val *
air_val_ptr_select(struct air_ctx *c, nir_def *cond, struct air_val *a, struct air_val *b)
{
   struct air_val *v = rzalloc(c->mem_ctx, struct air_val);
   v->kind = AIR_VAL_PTR_SELECT;
   v->def = cond;
   v->num_elems = 2;
   v->elems = rzalloc_array(c->mem_ctx, struct air_val *, 2);
   v->elems[0] = a;
   v->elems[1] = b;
   return v;
}

/* Is this value a pointer in any of the two senses? */
bool
air_is_pointer(const struct air_val *v)
{
   return v && (v->kind == AIR_VAL_PTR || v->kind == AIR_VAL_PTR_SELECT);
}

struct air_val *
air_retype_pointer(struct air_ctx *c, const struct air_val *v, const struct air_type *pointee)
{
   if (v->kind == AIR_VAL_PTR) {
      struct air_ptr p = v->ptr;
      p.pointee = pointee;
      return air_val_ptr(c, p);
   }
   return air_val_ptr_select(c, v->def, air_retype_pointer(c, v->elems[0], pointee),
                             air_retype_pointer(c, v->elems[1], pointee));
}

/* does it name a place in the table of textures, or of samplers? */
bool
air_in_table(const struct air_ptr *p)
{
   return p->class == AIR_PTR_TEXTURE || p->class == AIR_PTR_SAMPLER;
}

/* which one of the table */
nir_def *
air_table_index(struct air_ctx *c, const struct air_ptr *p)
{
   return p->offset ? nir_iadd_imm(&c->b, p->offset, p->binding) : nir_imm_int(&c->b, p->binding);
}

/* the same place said as a number alone, which another one can take the place of */
struct air_ptr
air_table_place(struct air_ctx *c, struct air_ptr p)
{
   p.offset = air_table_index(c, &p);
   p.binding = 0;
   return p;
}

/* A where COND, and B: numbers are selected, textures and samplers become one, and other pointers stay a choice */
struct air_val *
air_choose(struct air_ctx *c, nir_def *cond, struct air_val *a, struct air_val *b)
{
   if (a->kind == AIR_VAL_PTR && b->kind == AIR_VAL_PTR && air_in_table(&a->ptr) && a->ptr.class == b->ptr.class &&
       a->ptr.is_image == b->ptr.is_image) {
      struct air_ptr p = air_table_place(c, a->ptr);
      p.offset = nir_bcsel(&c->b, nir_i2b(&c->b, cond), p.offset, air_table_index(c, &b->ptr));
      return air_val_ptr(c, p);
   }
   if (air_is_pointer(a) && air_is_pointer(b))
      return air_val_ptr_select(c, cond, a, b);
   if (a->kind == AIR_VAL_SSA && b->kind == AIR_VAL_SSA && a->def->num_components == b->def->num_components &&
       a->def->bit_size == b->def->bit_size)
      return air_val_ssa(c, nir_bcsel(&c->b, cond, a->def, b->def));
   return air_error(c, "instruction: two values chosen at run time that are not of one shape"), NULL;
}

/* A load through a pointer this frontend could not resolve: load through BOTH
 * sides of the choice and select the values. That is the only form NIR has --
 * there is no select of pointers in the 32bit_index_offset model -- and it is
 * not free of consequence, so it is said out loud: both sides are read, so a
 * side that is not a valid place to read from is read anyway. In the shaders
 * that need this one side is a module constant array and the other a buffer
 * the pipeline binds, so both are readable; a pipeline that bound neither
 * would read a descriptor it did not set up.
 *
 * A side in an argument buffer loads as it would alone: a member's descriptor
 * becomes the binding it names, and a number is read.
 */
struct air_val *
air_load_choice(struct air_ctx *c, const struct air_val *v, const struct air_type *t, unsigned align)
{
   if (v->kind == AIR_VAL_PTR && v->ptr.class == AIR_PTR_ARGBUF)
      return air_argbuf_load(c, v->ptr, t, align);
   if (v->kind == AIR_VAL_PTR) {
      nir_def *d = air_load_ptr(c, v->ptr, t, align);
      return d ? air_val_ssa(c, d) : NULL;
   }
   if (v->kind != AIR_VAL_PTR_SELECT)
      return air_error(c, "instruction: a load through something that is not a pointer"), NULL;
   struct air_val *a = air_load_choice(c, v->elems[0], t, align);
   struct air_val *b = a ? air_load_choice(c, v->elems[1], t, align) : NULL;
   if (!a || !b)
      return NULL;
   air_note(c, "a pointer chosen at run time (`select` between two buffers): both sides "
               "are LOADED and the values selected, because NIR has no select of "
               "pointers -- so a side the pipeline left unbound is read anyway, and its "
               "value discarded");
   return air_choose(c, v->def, a, b);
}

/* -- a call through a pointer -- */

bool
air_call_function(struct air_ctx *c, const struct air_inst *in, const struct air_value *f)
{
   return f->name ? air_translate_call(c, in, f->name) : air_error(c, "instruction: a call of a function without a name");
}

static nir_block *
new_block(struct air_ctx *c)
{
   nir_block *block = nir_block_create(c->b.impl);
   exec_list_push_tail(&c->b.impl->body, &block->cf_node.node);
   block->cf_node.parent = &c->b.impl->cf_node;
   return block;
}

/* the function that `v` is, or each of those it is chosen from behind a branch of its own; what it returns goes into `regs` */
static bool
call_each(struct air_ctx *c, const struct air_inst *in, const struct air_val *v, const struct air_val *regs, nir_block *after)
{
   if (v->kind == AIR_VAL_PTR_SELECT) {
      nir_block *a = new_block(c), *b = new_block(c);
      nir_goto_if(&c->b, a, nir_i2b(&c->b, v->def), b);
      c->b.cursor = nir_after_block(a);
      if (!call_each(c, in, v->elems[0], regs, after))
         return false;
      c->b.cursor = nir_after_block(b);
      return call_each(c, in, v->elems[1], regs, after);
   }
   if (v->kind != AIR_VAL_PTR || v->ptr.class != AIR_PTR_FUNCTION)
      return air_error(c, "instruction: a call through a pointer that is not to a function of this module");
   /* a linked function's module numbers its own */
   if (v->ptr.binding >= c->m->num_functions || &c->m->functions[v->ptr.binding]->base != v->ptr.function)
      return air_error(c, "instruction: a call through a pointer to another module's function");
   if (!air_call_function(c, in, v->ptr.function) || (regs && !air_regs_store(c, regs, air_get(c, &in->base))))
      return false;
   if (after)
      nir_goto(&c->b, after);
   return true;
}

/* A function out of a table that a caller made (the four materials of a picture in Mercury's posters, chosen by a number in a buffer).
 * There is no jump to an address here, and none is needed: every function that can be meant was met on the way. */
bool
air_call_pointer(struct air_ctx *c, const struct air_inst *in, const struct air_val *v)
{
   if (v->kind != AIR_VAL_PTR_SELECT)
      return call_each(c, in, v, NULL, NULL);
   const struct air_type *t = in->base.type;
   const bool returns = t && t->kind != AIR_TYPE_VOID;
   nir_builder entry = nir_builder_at(nir_before_impl(c->b.impl));
   unsigned leaves = 0;
   struct air_val *regs = returns ? air_regs_new(c, &entry, t, &leaves) : NULL;
   if (returns && !regs)
      return false;
   nir_block *after = new_block(c);
   if (!call_each(c, in, v, regs, after))
      return false;
   c->b.cursor = nir_after_block(after);
   if (returns)
      air_set(c, &in->base, air_regs_load(c, regs));
   return true;
}
