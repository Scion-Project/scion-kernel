/*
 * Copyright © 2026 Darwin on redwood contributors
 * SPDX-License-Identifier: MIT
 */

/* Shared between air_to_nir.c, air_intrinsics.c, air_atomics.c, air_samplers.c, air_bicubic.c, air_argbuf.c, air_choice.c, air_slots.c, air_locals.c, air_groups.c and air_fc.c. */

#ifndef AIR_PRIVATE_H
#define AIR_PRIVATE_H

#include "air_module.h"
#include "nir_air.h"

#include "nir.h"
#include "nir_builder.h"

/* Where a pointer points. AIR's address spaces say which kind of memory;
 * which buffer, and the byte offset into it, the translator tracks itself
 * (docs/air.md section 3): no pointer in the corpus is ever stored to
 * memory or cast to an integer, so a pointer never has to become a number.
 */
enum air_ptr_class {
   AIR_PTR_NONE,
   AIR_PTR_UBO,           /* a constant buffer: .binding is its index */
   AIR_PTR_SSBO,          /* a device buffer */
   AIR_PTR_SHARED,        /* threadgroup memory */
   AIR_PTR_SCRATCH,       /* an alloca, or a program-scope variable */
   AIR_PTR_CONSTANT_DATA, /* a constant global: nir->constant_data */
   AIR_PTR_FUNCTION_CONSTANT, /* a function constant: .binding is its index */
   AIR_PTR_TEXTURE,       /* a texture handle; offset unused */
   AIR_PTR_SAMPLER,       /* a sampler handle */

   /* An ARGUMENT BUFFER (`air.indirect_buffer`): .binding is the set's number
    * in air_ctx.argbufs and .offset the byte offset into it. Nothing is ever
    * loaded from such a pointer as a value -- a load through it RESOLVES to
    * the member that byte offset names (air_argbuf_load), which is the whole of
    * why argument buffers need no addresses here.
    */
   AIR_PTR_ARGBUF,

   /* A LOCAL, OR A READ-ONLY GLOBAL, THAT HOLDS A POINTER -- kept as a
    * translation-time slot and not as memory, because a pointer in this
    * frontend is a resolution and has no bytes to put anywhere. .binding is
    * the slot's number in air_ctx.slots, and a slot holds a whole air_val, so
    * what comes back out of one may itself be a texture or a sampler.
    *
    * Only a whole load or store at offset 0 reaches a slot. That is not a
    * simplification: the two shapes this exists for are `alloca ptr
    * addrspace(2)` followed by a store of a sampler argument, and
    * `constant %"struct.metal::sampler" { ptr addrspace(2) @__air_sampler_state }`
    * read through a getelementptr whose every index is zero -- and offset 0 of
    * a struct is offset 0 of its first member, transitively, which is the only
    * byte arithmetic a tree of values can answer. Anything else is refused by
    * name rather than resolved to whichever member the offset happened to land
    * on (air_slots.c, air_slot_at_zero).
    */
   AIR_PTR_SLOT,

   /* A FUNCTION: .binding is its number in air_module.functions. It is only ever put somewhere, taken out again and called, and what
    * is called has to be known while translating. */
   AIR_PTR_FUNCTION,
};

struct air_ptr {
   enum air_ptr_class class;
   unsigned binding;
   bool is_image;                    /* a texture the shader writes: an image, not a view */
   nir_def *offset;                  /* bytes, 32-bit; NULL means zero. A texture's or a sampler's: bindings (air_choice.c) */
   const struct air_type *pointee;   /* for sizes, and for loads without a type */
   const struct air_value *function; /* AIR_PTR_FUNCTION's */
};

enum air_val_kind {
   AIR_VAL_NONE,
   AIR_VAL_SSA,   /* a scalar or vector */
   AIR_VAL_AGG,   /* a struct or array, as a tree of values */
   AIR_VAL_PTR,

   /* A POINTER as a value rather than a resolution. air_ptr is *(where, byte
    * offset)* decided while translating, which is what lets this frontend emit
    * load_ubo at Metal's own index with no descriptor indirection; a pointer
    * CHOSEN at run time has no such resolution, so the choice itself is kept
    * and made where the pointer is used. A pointer STORED to memory is the
    * other half of the same problem and has no form here at all -- see
    * docs/air.md section 3 for what that costs.
    */

   /* `select i1 %c, ptr %a, ptr %b`: .def is the condition and .elems[0..1]
    * are the two pointers. A LOAD through it loads BOTH and selects the
    * values, which is the only form NIR has; that is why it leaves a note.
    */
   AIR_VAL_PTR_SELECT,
};

struct air_val {
   enum air_val_kind kind;
   nir_def *def;
   struct air_ptr ptr;
   unsigned num_elems;
   struct air_val **elems;
};

/* One member of an argument buffer, as `air.struct_type_info` declares it and
 * the module's own struct type confirms it.
 *
 * Keyed on `offset` and not on the member number, which is what makes the
 * three shapes SPIRV-Cross emits one case: a buffer member is the pointer
 * itself, while a texture or sampler member is a one-field
 * `metal::texture2d` / `metal::sampler` wrapper whose field sits at byte 0 of
 * it -- so the extra `getelementptr` into the wrapper adds nothing to the
 * offset and resolves by the same lookup (docs/air.md section 8.2).
 */
struct air_argbuf_member {
   uint64_t offset;        /* bytes from the start of the set: the KEY */
   enum air_resource_kind kind;
   unsigned metal_id;      /* the member's own air.location_index: Metal's [[id(n)]] */
   unsigned index;         /* the flat per-kind index this frontend allocated */

   /* A buffer member: 1 device, 2 constant. The metadata does not say -- not
    * one of the 82 048 members of Resident Evil 4's 7 857 argument buffers
    * carries `air.address_space` -- so this comes from the module's own struct
    * type, and every load through the member checks the pointer it loads
    * against it (air_argbuf_load). 0 for a texture or a sampler.
    */
   unsigned addrspace;
   bool read, write;
   bool data;              /* a number (air.indirect_constant): bytes of the set itself, and no binding of its own */
   unsigned size;
   const char *name, *type_name;
   const struct air_md *node;   /* the member's own air.indirect_argument descriptor */
};

/* An argument buffer has at most as many members, an array of descriptors being as many as its elements */
#define AIR_MAX_ARGBUF_ARRAY 1024

struct air_argbuf {
   unsigned metal_index;   /* the SET's own Metal [[buffer(n)]] */
   unsigned size;          /* air.buffer_size */
   bool device;            /* a `device` set: its numbers can be written */
   bool has_data;          /* some of its members are numbers ... */
   bool data_bound;        /* ... and the set is bound as a buffer for them */
   const struct air_md *node;
   unsigned param;         /* the entry point's parameter the set arrives as */
   const char *name, *type_name;
   unsigned num_members;
   struct air_argbuf_member *members;
};

struct air_fc_resolved {
   const char *name;
   uint32_t index;
   uint32_t type;       /* MTLDataType */
   bool required;
   bool supplied;
   uint8_t bytes[32];
};

/* Locals that hold pointers, over the attempts at one shader (air_locals.c) */
struct air_locals {
   void *mem_ctx;
   bool in_memory;       /* this attempt keeps them in memory, and not in slots */
   bool met;             /* there is one */
   bool crossed;         /* a slot was written over by another block than wrote it */
   bool again;           /* an address was met whose pointer is to be asked at run time ... */
   uint32_t *run_time;   /* ... and all of these */
   unsigned num_run_time;
};

struct air_ctx {
   void *mem_ctx;
   const struct air_module *m;
   const struct air_function *fn;
   nir_shader *nir;
   nir_builder b;

   const struct air_to_nir_options *options;
   struct air_shader_info *info;

   /* translated values, keyed on const struct air_value * */
   struct hash_table *values;
   /* air_block * -> nir_block * */
   struct hash_table *blocks;
   /* a cursor in each block, before its terminator, where phi stores go */
   struct hash_table *phi_cursors;
   /* phi -> nir register decl */
   struct hash_table *phi_regs;
   /* Where this function's constants are built: the top of its entry block,
    * which dominates every use of them. air_get caches a constant the first
    * time it is asked for, so the def has to be somewhere every later block
    * can see; built at the cursor of the first use, a constant shared by a
    * branch and the block after it is a non-dominating use, and nir_repair_ssa
    * turns that into undef on the path that misses the branch.
    */
   nir_cursor const_cursor;
   /* set while a constant is being built there, so that the elements of an
    * aggregate constant -- which come through air_get too -- keep appending
    * after it instead of each restoring the cursor to where the aggregate
    * itself will go, which put a vec before the components it reads */
   bool in_const;

   /* A call of another function in the module becomes a nir_call, and
    * nir_inline_functions folds it in afterwards. These two carry the state
    * that needs: the functions already translated, so a callee shared by two
    * call sites is translated once, and -- while a callee is being
    * translated -- where its `ret` stores, since a NIR call returns nothing and
    * the convention is out-parameters before the others: one for each number in
    * the type it returns, a struct's member after member, a matrix's column
    * after column. ret_type is NULL while the entry point is being translated,
    * which is how emit_return tells the two apart.
    */
   struct hash_table *fns;
   const struct air_type *ret_type;
   nir_deref_instr **ret_fields;

   /* fcp_global()'s index of the module's stores (air_to_nir.c), made at the first question; NULL until then */
   struct hash_table *fcp_stores;

   /* ... and the members of a returned struct that are POINTERS (or hold one): a
    * texture, a sampler, a buffer at an offset. Those are resolutions made at
    * translation time and not NIR values, so they take no parameter either; the
    * callee's `ret` leaves what it returned here, by member number, and the
    * call site rebuilds each in its own builder (rebind_here). Core Image's
    * stitched kernels need it: `_ci_sampler_builder` returns the
    * `coreimage::Sampler` it was handed the parts of -- { texture2d, sampler,
    * a pointer to the matrix in the uniform buffer, float2 } -- and the next
    * call takes those members as arguments. NULL except while a callee whose
    * return type holds a pointer is being translated. ret_ptrs_set counts the
    * `ret`s that have filled it: a second one must return the same pointers.
    */
   struct air_val **ret_ptrs;
   unsigned ret_ptrs_set;

   /* What each module global resolves to, decided once (plan_globals) and
    * turned into a value in whichever function needs it (materialise_globals).
    * The two are separate because the deciding half has side effects that must
    * happen once -- it appends inline samplers to info->resources and lays out
    * shared and scratch memory -- while the making half emits an nir_def for
    * the byte offset, and a def belongs to the impl that created it. Copying
    * the entry point's values into a callee instead left the callee using the
    * caller's defs, which is a cross-function def/use: nir_repair_ssa then
    * asks the wrong function for its dominance metadata and asserts.
    */
   struct air_global_plan {
      enum air_ptr_class class;
      unsigned binding;
      unsigned offset;      /* bytes, when has_offset */
      bool has_offset;
      bool skip;            /* llvm.* lists, and anything that failed */

      /* A PROGRAM-SCOPE VARIABLE THAT IS A VALUE, not memory. Set by
       * plan_global_folding for a scalar integer global that the module only
       * ever loads and stores WHOLE, whose single store is in its
       * air.static_init constructor, and whose address never escapes. `known`
       * and `bits` are then filled when that store is translated and the value
       * turns out to be a constant -- which it is when it came from a function
       * constant -- and every later load answers with the constant instead of
       * a load_scratch. The scratch slot is still allocated and still written:
       * the fold is an answer on top of memory that is there, not a promise
       * that nothing reads it (air_to_nir.c, AIR_OP_LOAD).
       */
      bool fold;
      bool known;
      uint64_t bits;
      unsigned bit_size;
   } *global_plan;

   /* The modules of the linked functions (air_to_nir_options.linked_functions) that a call has reached, read once
    * each: a second call of one meets the same air_function, so translate_callee's cache applies. */
   struct air_linked_module {
      const char *name;
      struct air_module *m;
      const struct air_function *f;
      struct air_global_plan *plan;
   } *linked;
   unsigned num_linked;
   /* A call of a visible function the pipeline did not link (RenderBox's custom_blend.MTL_VISIBLE_FN_REF with
    * has_custom_blend false): a debug_break marks it, and it is refused only if a marker is still there once the
    * function constants have folded the branches (Metal links what is left after specialisation). */
   const char *unlinked_name;
   unsigned unlinked_base, unlinked_num;

   /* The translation-time slots: locals and read-only globals that hold a
    * POINTER. Grown as allocas are met; the read-only globals reserve theirs
    * in plan_globals, before any body is translated, and materialise_globals
    * fills each one from the global's initialiser in whatever builder is
    * asking -- the same rule the offsets follow, and for the same reason.
    */
   struct air_slot {
      struct air_val *val;
      const struct air_type *type;      /* what a whole load of it yields */
      const struct air_value *init;     /* a read-only global's initialiser, or NULL */
      bool is_copy;                     /* made for a callee from its caller's slot: read, never written */
      bool written;
      nir_block *block;                 /* the only one that wrote it, or NULL: several did (air_slot_written) */
   } *slots;
   unsigned num_slots;

   /* air_locals.c: how such locals are kept in this attempt, and, in memory, what is known of the pointers in them */
   struct air_locals *locals;
   struct air_local_pointer *local_pointers;
   unsigned num_local_pointers;

   /* the module's variables that are bindings (translate_global_bindings), and the slot each one's pointer is in */
   struct air_global_binding {
      const struct air_global *global;
      unsigned slot;
   } *global_bindings;
   unsigned num_global_bindings;

   /* The reserved texture slot the null texture lives in, or -1 before anything
    * has asked for one. Allocated once per shader and shared by every
    * air.get_null_texture_* call in it, because a module with fifteen of them
    * (fixed_frag_lph_cph) wants one zero texture and not fifteen.
    */
   int null_texture_index;

   /* what the entry point's parameters are */
   unsigned num_params;
   struct air_val **params;

   /* the argument buffers the entry point declares, in the order its input
    * metadata lists them, which is the order their members are numbered in */
   unsigned num_argbufs;
   struct air_argbuf *argbufs;

   /* outputs, in the order of the returned struct's fields */
   unsigned num_outputs;
   struct {
      unsigned location;      /* gl_varying_slot or gl_frag_result */
      unsigned index;         /* dual-source index */
      nir_variable *var;
      nir_variable *var2;     /* CLIP_DIST1 when clip_count > 4 */
      unsigned clip_count;    /* >0 for air.clip_distance (1..8 planes) */
      bool absent;            /* under a function constant that does not hold: nothing is stored */
   } *outputs;

   unsigned scratch_size;
   unsigned shared_size;
   unsigned tg_param_plus1;   /* the [[threadgroup(0)]] argument's parameter + 1; 0 none */

   /* module-scope variables, by their air_global */
   struct hash_table *globals;

   /* resolved function constants (air_fc.c) */
   struct air_fc_resolved *fc_resolved;
   unsigned num_fc_resolved;

   char error[256];
};

bool air_error(struct air_ctx *c, const char *fmt, ...) PRINTFLIKE(2, 3);

/* value bookkeeping */
struct air_val *air_val_ssa(struct air_ctx *c, nir_def *def);
struct air_val *air_val_ptr(struct air_ctx *c, struct air_ptr ptr);
struct air_val *air_get(struct air_ctx *c, const struct air_value *v);

/* air_choice.c: a pointer chosen while the shader runs */
struct air_val *air_val_ptr_select(struct air_ctx *c, nir_def *cond, struct air_val *a, struct air_val *b);
bool air_is_pointer(const struct air_val *v);   /* chosen or not */
bool air_type_holds_pointer(const struct air_type *t);
bool air_in_table(const struct air_ptr *p);     /* a texture or a sampler: a number of a binding, which can be chosen */
nir_def *air_table_index(struct air_ctx *c, const struct air_ptr *p);
struct air_ptr air_table_place(struct air_ctx *c, struct air_ptr p);
struct air_val *air_choose(struct air_ctx *c, nir_def *cond, struct air_val *a, struct air_val *b);
struct air_val *air_retype_pointer(struct air_ctx *c, const struct air_val *v, const struct air_type *pointee);
struct air_val *air_load_choice(struct air_ctx *c, const struct air_val *v, const struct air_type *t, unsigned align);
bool air_call_function(struct air_ctx *c, const struct air_inst *in, const struct air_value *f);
bool air_call_pointer(struct air_ctx *c, const struct air_inst *in, const struct air_val *v);

/* a number, or a tree of them, in registers (air_regs.c) */
struct air_val *air_regs_new(struct air_ctx *c, nir_builder *entry, const struct air_type *t, unsigned *leaves);
struct air_val *air_regs_load(struct air_ctx *c, const struct air_val *regs);
bool air_regs_store(struct air_ctx *c, const struct air_val *regs, const struct air_val *v);
void air_set(struct air_ctx *c, const struct air_value *v, struct air_val *val);
struct air_val *air_val_agg(struct air_ctx *c, unsigned n);

/* air_slots.c: a local that holds pointers, as a slot: a new one; what a load of WANT at its start gives; is V a pointer to its start,
 * or to a place in it that is known; the cell such a place and the type WANT name; the one of several an offset chooses while the
 * shader runs; and the note a write leaves, OVER a value that was there */
#define SLOT_CHOICES_MOST 64
unsigned air_slot_new(struct air_ctx *c, const struct air_type *type, const struct air_value *init);
struct air_val *air_slot_at_zero(struct air_val *v, const struct air_type *want);
bool air_slot_base(struct air_ctx *c, const struct air_val *v, unsigned *index);
bool air_slot_at_const(struct air_ctx *c, const struct air_val *v, unsigned *index, uint64_t *off);
struct air_val **air_slot_cell(struct air_ctx *c, unsigned s, uint64_t off, const struct air_type *want);
struct air_val *air_slot_at_choice(struct air_ctx *c, const struct air_val *p, const struct air_type *want);
void air_slot_written(struct air_ctx *c, struct air_slot *slot, bool over);

/* air_locals.c: a local that holds pointers, in memory: a value of TYPE out of it, into it, and what is known of the pointers in
 * BYTES that were copied */
struct air_val *air_local_load(struct air_ctx *c, struct air_ptr from, const struct air_type *type, unsigned align);
bool air_local_store(struct air_ctx *c, struct air_ptr to, const struct air_val *v, const struct air_type *type, unsigned align);
bool air_local_copy(struct air_ctx *c, struct air_ptr to, struct air_ptr from, uint64_t bytes);
/* one attempt at a module, for air_to_nir() (air_locals.c) */
nir_shader *air_translate_module(void *mem_ctx, const void *bitcode, size_t size, const char *entry_point,
                                 const struct air_to_nir_options *options, const nir_shader_compiler_options *nir_options,
                                 struct air_shader_info *info, const char **error, struct air_locals *locals);

/* an SSA value, with aggregates and pointers refused */
nir_def *air_get_ssa(struct air_ctx *c, const struct air_value *v);

/* the NIR type of an AIR type: bit size and components */
unsigned air_nir_bit_size(struct air_ctx *c, const struct air_type *t);
unsigned air_narrow_bits(struct air_ctx *c, const struct air_type *t);
unsigned air_nir_components(const struct air_type *t);

/* Records that the shader was translated with a caveat: what it asked for and
 * what was done instead (air_shader_info.notes). Not an error -- translation
 * continues -- and not a warning about our own code: it is for a thing the
 * hardware or this frontend cannot do exactly, where doing something else is
 * still correct. Refusing is air_error; passing over it in silence is the one
 * option this is here to remove.
 */
void air_note(struct air_ctx *c, const char *fmt, ...) PRINTFLIKE(2, 3);

/* memory, by the pointer's class */
/* The reserved texture slot a null texture lives in, allocated on the first
 * air.get_null_texture_* of a shader and shared by the rest of them. Negative
 * when it does not fit, with the reason already in c->error. Across the file
 * boundary because the interface half decides it and the INTRINSIC half asks
 * (air_intrinsics.c).
 */
int air_null_texture_slot(struct air_ctx *c);

nir_def *air_load_ptr(struct air_ctx *c, struct air_ptr ptr, const struct air_type *type,
                      unsigned align);
bool air_store_ptr(struct air_ctx *c, struct air_ptr ptr, nir_def *value, unsigned align);
bool air_store_through(struct air_ctx *c, const struct air_value *ptr_op, nir_def *value,
                       const struct air_type *stype);
struct air_ptr air_ptr_add(struct air_ctx *c, struct air_ptr ptr, nir_def *bytes);

/* air_fc.c: function constant resolution, lookup, and folding */
bool air_fc_resolve(struct air_ctx *c);
bool air_fc_is_defined(const struct air_ctx *c, unsigned index);
nir_def *air_fc_load(struct air_ctx *c, struct air_ptr ptr, unsigned comps,
                     unsigned bits, bool as_bool);

/* air.* and llvm.* calls; the result is set on the instruction by the callee */
bool air_translate_call(struct air_ctx *c, const struct air_inst *in, const char *name);
/* a call of a function defined in this module, folded in by nir_inline_functions */
bool air_call_in_module(struct air_ctx *c, const struct air_inst *in, const char *name);

/* the dot-separated parts of an air.* name, after "air." */
#define AIR_MAX_PARTS 8
/* 48 and not 32: air.normalize_function_constant_predicate's first part is 37
 * characters, and at 32 split_name refused the whole name rather than the
 * operation -- "a name this cannot take apart", which reads like a malformed
 * module and was a buffer. It is the longest part in Apple's own vocabulary
 * list (section 3.2); the longest multi-part name there,
 * air.next_intersection_query.instancing.triangle_data, has no part over 14.
 */
struct air_name {
   unsigned num;
   char part[AIR_MAX_PARTS][48];
};

/* air_atomics.c: air.atomic.{global,local}.* */
bool air_atomic_op(struct air_ctx *c, const struct air_inst *in, const struct air_name *n);
void air_lower_float_atomics(nir_shader *nir);

/* air_samplers.c: a sampler the shader declares itself (a `__air_sampler_state` global): a resource past the API's samplers,
 * and, with PL, the global's plan */
bool air_plan_sampler(struct air_ctx *c, const struct air_global *g, const char *name, struct air_global_plan *pl);

/* air_bicubic.c: what a sampler with filter::bicubic sees */
void air_lower_bicubic(struct air_ctx *c);

/* air_argbuf.c: an argument that is an argument buffer; a binding for each of its members, where only the interface is asked
 * for; what a load through it means; and a pointer to a number in it as one into the buffer it is in (false: a descriptor) */
bool air_translate_argbuf(struct air_ctx *c, const struct air_md *node, unsigned param);
void air_allocate_argbufs(struct air_ctx *c);
struct air_val *air_argbuf_load(struct air_ctx *c, struct air_ptr ptr, const struct air_type *type, unsigned align);
bool air_argbuf_number(struct air_ctx *c, struct air_ptr *ptr);
/* a binding of the shader's, or NULL when NODE says something that is refused */
struct air_resource *air_add_resource(struct air_ctx *c, enum air_resource_kind kind, unsigned index, unsigned size,
                                      bool read, bool write, unsigned param, const struct air_md *node);

/* air_groups.c: air.simd_* and air.quad_*. handled: the name is one of them */
/* the rarer ones (air_more.c) and pixels in one word (air_pack.c) */
bool air_more_llvm_op(struct air_ctx *c, const struct air_inst *in, const char *name);
bool air_more_op(struct air_ctx *c, const struct air_inst *in, const struct air_name *n, bool *handled);
nir_def *air_reverse_bits(nir_builder *b, nir_def *x);
nir_def *air_cube_texel(struct air_ctx *c, const struct air_inst *in, const struct air_name *n, unsigned *arg, nir_def *coord, bool array);
bool air_pack_op(struct air_ctx *c, const struct air_inst *in, const struct air_name *n);
bool air_group_op(struct air_ctx *c, const struct air_inst *in, const struct air_name *n, bool *handled);

#endif /* AIR_PRIVATE_H */
