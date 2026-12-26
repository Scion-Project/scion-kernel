/*
 * Copyright © 2026 Darwin on redwood contributors
 * SPDX-License-Identifier: MIT
 */

/* A LOCAL THAT HOLDS POINTERS, KEPT IN MEMORY.
 *
 * A pointer in this frontend is a place found while translating, and has no bytes. So a local that holds one is a slot, a tree of
 * values the translator keeps for itself (AIR_PTR_SLOT). That is enough for a sampler or a texture put down and picked up again, and
 * for not much more: a slot cannot be written by a function that was handed it, nor in pieces that are not its members, and what a
 * branch wrote last is what everything after it reads.
 *
 * AvatarKit's fragment functions (a Memoji's skin, hair and eyes) carry one large struct of numbers, textures and buffers through a
 * dozen functions that all write it. For those the shader is translated once more with such locals as what they are, scratch memory.
 * The numbers in them then need nothing special. For a pointer there is a table beside the memory, by address: which kind of memory
 * and which binding the pointer stored there is into, facts of the translation; its byte offset, or which one of the textures, is a
 * number that can be in the memory itself where it is not one constant.
 *
 * An address is a constant: a local's place is one for the whole shader, a callee's local too (nothing here calls itself), and a
 * member of a struct is a constant further. A pointer looked for at an address only known when the shader runs is refused.
 *
 * What a load at an address gives must hold however the blocks come to run. Within one block the stores are in order. A second store
 * from ANOTHER block that puts something else there makes the address one that is asked at run time, from the first load on: the
 * shader is translated again with that known (air_locals.run_time). Pointers into two different buffers cannot be told apart by a
 * number, and are refused. */

#include "air_private.h"

#include "nir_builder.h"

/* a shader is translated again for the addresses it was found to need at run time: more often than this and it is refused */
#define AIR_LOCAL_ATTEMPTS 8

struct air_local_pointer {
   uint32_t at;
   struct air_ptr ptr;     /* its offset is a constant's def, or anything where run_time */
   uint32_t offset;        /* not run_time: the constant */
   bool run_time;          /* the offset is the number in memory */
   nir_block *block;       /* the only one that stored here, or NULL: several did */
};

static bool
known_run_time(const struct air_ctx *c, uint32_t at)
{
   for (unsigned i = 0; i < c->locals->num_run_time; i++)
      if (c->locals->run_time[i] == at)
         return true;
   return false;
}

static void
ask_at_run_time(struct air_ctx *c, uint32_t at)
{
   struct air_locals *l = c->locals;
   if (known_run_time(c, at))
      return;
   l->run_time = reralloc(l->mem_ctx, l->run_time, uint32_t, l->num_run_time + 1);
   l->run_time[l->num_run_time++] = at;
   l->again = true;
}

static struct air_local_pointer *
pointer_at(struct air_ctx *c, uint32_t at)
{
   for (unsigned i = 0; i < c->num_local_pointers; i++)
      if (c->local_pointers[i].at == at)
         return &c->local_pointers[i];
   return NULL;
}

static struct air_local_pointer *
new_pointer_at(struct air_ctx *c, uint32_t at)
{
   c->local_pointers = reralloc(c->mem_ctx, c->local_pointers, struct air_local_pointer, c->num_local_pointers + 1);
   struct air_local_pointer *l = &c->local_pointers[c->num_local_pointers++];
   *l = (struct air_local_pointer) { .at = at };
   return l;
}

static bool
constant_offset(const struct air_ptr *p, uint32_t *offset)
{
   *offset = 0;
   if (!p->offset)
      return true;
   if (!nir_src_is_const(nir_src_for_ssa(p->offset)))
      return false;
   *offset = nir_src_as_uint(nir_src_for_ssa(p->offset));
   return true;
}

static bool
same_place(const struct air_local_pointer *l, const struct air_ptr *p, bool constant, uint32_t offset)
{
   return !l->run_time && constant && l->ptr.class == p->class && l->ptr.binding == p->binding &&
          l->ptr.is_image == p->is_image && l->offset == offset;
}

/* V, which is a pointer or nothing at all, put at the address AT, which TO is a pointer to */
static bool
store_pointer(struct air_ctx *c, struct air_ptr to, uint32_t at, const struct air_val *v)
{
   if (v->kind == AIR_VAL_PTR_SELECT)
      return air_error(c, "instruction: a pointer chosen at run time stored into a local with other things in it");
   struct air_local_pointer *l = pointer_at(c, at);
   /* nothing may be read through a null pointer or one that was never made: whatever is there already is as good */
   if (l && (v->kind != AIR_VAL_PTR || v->ptr.class == AIR_PTR_NONE))
      return true;

   struct air_ptr p = v->kind == AIR_VAL_PTR ? v->ptr : (struct air_ptr) { .class = AIR_PTR_NONE };
   nir_block *here = nir_cursor_current_block(c->b.cursor);
   uint32_t offset;
   bool constant = constant_offset(&p, &offset);
   if (known_run_time(c, at) && p.class != AIR_PTR_NONE)
      constant = false;
   if (l && l->ptr.class != AIR_PTR_NONE && l->block != here) {
      /* another block's: the same place, or one that a number can tell from it */
      if (same_place(l, &p, constant, offset)) {
         l->block = NULL;
         return true;
      }
      const bool both_in_table = air_in_table(&p) && l->ptr.class == p.class && l->ptr.is_image == p.is_image;
      if (!both_in_table && (l->ptr.class != p.class || l->ptr.binding != p.binding))
         return air_error(c, "instruction: a local that holds a pointer into one buffer on one path and into another on "
                             "the next");
      if (!l->run_time)
         ask_at_run_time(c, at);   /* what was loaded from here so far is wrong: this translation is not the last */
      constant = false;
      here = NULL;
   }
   if (!l)
      l = new_pointer_at(c, at);
   l->block = here;
   l->run_time = !constant;
   l->offset = offset;
   if (!constant) {
      if (air_in_table(&p))
         p = air_table_place(c, p);
      nir_def *number = p.offset ? p.offset : nir_imm_int(&c->b, 0);
      if (!air_store_ptr(c, to, number, 4))
         return false;
   }
   l->ptr = p;
   return true;
}

static struct air_val *
load_pointer(struct air_ctx *c, struct air_ptr from, uint32_t at)
{
   static const struct air_type u32 = { .kind = AIR_TYPE_INT, .bits = 32 };
   struct air_local_pointer *l = pointer_at(c, at);
   if (!l)
      return air_error(c, "instruction: a load from a local that holds a pointer and has not been written"), NULL;
   struct air_ptr p = l->ptr;
   if (p.class != AIR_PTR_NONE)
      p.offset = l->run_time ? air_load_ptr(c, from, &u32, 4) : nir_imm_int(&c->b, l->offset);
   return air_val_ptr(c, p);
}

/* the members of a struct or the elements of an array, one after another */
static unsigned
parts_of(const struct air_type *t)
{
   return t->kind == AIR_TYPE_STRUCT ? t->num_members :
          t->kind == AIR_TYPE_ARRAY && t->count <= UINT16_MAX ? (unsigned)t->count : 0;
}

static const struct air_type *
part_of(struct air_ctx *c, const struct air_type *t, unsigned i, uint64_t *offset)
{
   if (t->kind == AIR_TYPE_STRUCT) {
      *offset = air_struct_member_offset(c->m, t, i);
      return t->members[i];
   }
   *offset = i * air_type_alloc_size(c->m, t->elem);
   return t->elem;
}

static bool
as_wide_as_a_pointer(const struct air_type *t)
{
   return t->kind == AIR_TYPE_INT && t->bits == 64;
}

/* one known about the whole aligns each part no better than its place in it */
static unsigned
align_of_part(unsigned align, uint64_t offset)
{
   return offset ? MIN2(align, (unsigned)(offset & -offset)) : align;
}

static bool
address_of(struct air_ctx *c, const struct air_ptr *p, uint32_t *at)
{
   return constant_offset(p, at) ||
          air_error(c, "instruction: a pointer in a local at an offset only known when the shader runs");
}

struct air_val *
air_local_load(struct air_ctx *c, struct air_ptr from, const struct air_type *type, unsigned align)
{
   uint32_t at;
   if (type->kind == AIR_TYPE_POINTER)
      return address_of(c, &from, &at) ? load_pointer(c, from, at) : NULL;
   if (as_wide_as_a_pointer(type) && constant_offset(&from, &at) && pointer_at(c, at))
      return load_pointer(c, from, at);   /* as a number of its width, which it was stored as or will be a pointer again */
   if (type->kind != AIR_TYPE_STRUCT && type->kind != AIR_TYPE_ARRAY) {
      nir_def *def = air_load_ptr(c, from, type, align);
      return def ? air_val_ssa(c, def) : NULL;
   }
   align = align ? align : air_type_abi_align(c->m, type);
   struct air_val *v = air_val_agg(c, parts_of(type));
   for (unsigned i = 0; i < v->num_elems; i++) {
      uint64_t offset;
      const struct air_type *part = part_of(c, type, i, &offset);
      v->elems[i] = air_local_load(c, air_ptr_add(c, from, nir_imm_int(&c->b, offset)), part, align_of_part(align, offset));
      if (!v->elems[i])
         return NULL;
   }
   return v;
}

bool
air_local_store(struct air_ctx *c, struct air_ptr to, const struct air_val *v, const struct air_type *type, unsigned align)
{
   uint32_t at;
   if (type->kind == AIR_TYPE_POINTER || air_is_pointer(v))
      return address_of(c, &to, &at) && store_pointer(c, to, at, v);
   if (as_wide_as_a_pointer(type) && constant_offset(&to, &at) && pointer_at(c, at))
      return air_error(c, "instruction: a number stored into a local where it holds a pointer");
   if (v->kind == AIR_VAL_NONE)
      return true;   /* undefined: whatever is there */
   if (v->kind == AIR_VAL_SSA)
      return air_store_ptr(c, to, v->def, align);
   if (v->kind != AIR_VAL_AGG || v->num_elems != parts_of(type))
      return air_error(c, "instruction: a store of a value whose parts are not its type's");
   align = align ? align : air_type_abi_align(c->m, type);
   for (unsigned i = 0; i < v->num_elems; i++) {
      uint64_t offset;
      const struct air_type *part = part_of(c, type, i, &offset);
      if (v->elems[i] && !air_local_store(c, air_ptr_add(c, to, nir_imm_int(&c->b, offset)), v->elems[i], part,
                                          align_of_part(align, offset)))
         return false;
   }
   return true;
}

/* BYTES copied from one local to another: the numbers go with the bytes, and here goes what the table says of them */
bool
air_local_copy(struct air_ctx *c, struct air_ptr to, struct air_ptr from, uint64_t bytes)
{
   uint32_t src, dst;
   if (!c->num_local_pointers || to.class != AIR_PTR_SCRATCH || from.class != AIR_PTR_SCRATCH ||
       !constant_offset(&from, &src) || !constant_offset(&to, &dst))
      return true;
   for (unsigned i = 0, known = c->num_local_pointers; i < known; i++) {
      const uint32_t at = c->local_pointers[i].at;
      if (at < src || at - src >= bytes)
         continue;
      nir_def *further = nir_imm_int(&c->b, at - src);
      struct air_val *v = load_pointer(c, air_ptr_add(c, from, further), at);
      if (!v || !store_pointer(c, air_ptr_add(c, to, further), dst + (at - src), v))
         return false;
   }
   return true;
}

/* Slots first, which cost a shader nothing. Memory where they refuse, and where they would have given a wrong answer; and memory
 * once more for every address that turned out to be one to ask at run time. */
nir_shader *
air_to_nir(void *mem_ctx, const void *bitcode, size_t size, const char *entry_point,
           const struct air_to_nir_options *options,
           const nir_shader_compiler_options *nir_options,
           struct air_shader_info *info, const char **error)
{
   struct air_locals locals = { .mem_ctx = ralloc_context(NULL) };
   const char *why = NULL;   /* the first refusal: the slots' says what the shader does, the memory's only how that went */
   nir_shader *nir = NULL;
   for (unsigned attempt = 0; attempt < AIR_LOCAL_ATTEMPTS; attempt++) {
      const char *refusal = NULL;
      nir = air_translate_module(mem_ctx, bitcode, size, entry_point, options, nir_options, info, &refusal, &locals);
      why = why ? why : refusal;
      const bool again = locals.in_memory ? nir && locals.again : locals.met && (!nir || locals.crossed);
      if (!again)
         break;
      locals.in_memory = true;
      locals.again = false;
      ralloc_free(nir);
      nir = NULL;
   }
   if (!nir && !why)
      why = ralloc_strdup(mem_ctx, "instruction: a local whose pointers never settled");
   if (error)
      *error = nir ? NULL : why;
   ralloc_free(locals.mem_ctx);
   return nir;
}
