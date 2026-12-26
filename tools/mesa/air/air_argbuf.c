/*
 * Copyright © 2026 Darwin on redwood contributors
 * SPDX-License-Identifier: MIT
 */

/* Argument buffers: a struct of buffers, textures and samplers behind one binding (docs/air.md, 8.2). */

#include "air_private.h"
#include "air_md.h"

/* The module's own declaration of a named struct type, by that name.
 *
 * This is the SECOND statement of what an argument buffer holds. Apple's
 * metadata is the first; it names every member's kind, index and access but
 * not its address space -- not one of the 82 048 members of Resident Evil 4's
 * 7 857 argument buffers carries `air.address_space` -- and a constant buffer
 * bound as a device buffer is a shader reading the wrong descriptor with
 * nothing to say so. The struct type says it, member by member, and the two
 * descriptions are checked against each other before anything is bound: the
 * member count, every member's byte offset and every member's size. They
 * agree on all 7 857 sets of that library, which is what makes using it a
 * reading rather than a guess.
 */
static const struct air_type *
named_struct(const struct air_module *m, const char *name)
{
   for (unsigned i = 0; i < m->num_types; i++)
      if (m->types[i].kind == AIR_TYPE_STRUCT && !m->types[i].opaque &&
          m->types[i].name && !strcmp(m->types[i].name, name))
         return &m->types[i];
   return NULL;
}

/* The `air.*` key of a descriptor this frontend does not bind, for the refusal
 * to name -- `air.command_buffer` and `air.render_pipeline_state` are the two
 * in reach, both in the one kernel of Resident Evil 4 that encodes draws on
 * the GPU. The housekeeping keys every descriptor carries are skipped so that
 * the message names the kind and not the first word in the node.
 */
static const char *
descriptor_kind_key(const struct air_md *desc)
{
   static const char *const plumbing[] = {
      "air.location_index", "air.arg_name", "air.arg_type_name", "air.arg_type_size",
      "air.arg_type_align_size", "air.struct_type_info", "air.address_space",
      "air.buffer_size", "air.read", "air.write", "air.read_write", "air.sample",
      "air.arg_unused", "air.raster_order_group", "air.indirect_argument",
   };
   for (unsigned i = 0; i < (desc ? desc->num_ops : 0); i++) {
      const char *s = md_str(desc, i);
      if (!s || strncmp(s, "air.", 4))
         continue;
      bool known = false;
      for (unsigned k = 0; k < ARRAY_SIZE(plumbing); k++)
         known |= !strcmp(s, plumbing[k]);
      if (!known)
         return s;
   }
   return NULL;
}

/* -- the member table -- */

/* `air.struct_type_info` of an argument buffer, into a member table.
 *
 * The shape, read off Apple's own output: five fixed fields -- byte offset,
 * size, how many (0: not an array; the size is one element's), the type name,
 * the member name -- and then the key
 * `air.indirect_argument` and a node, which is an ORDINARY resource
 * descriptor. It differs from a direct `air.buffer` / `air.texture` /
 * `air.sampler` argument in one operand, the leading integer, which is the
 * member's number in the set where a direct argument's is its parameter
 * number. So everything needed to bind it is in the vocabulary
 * translate_input has read since the beginning.
 *
 * Two members are no descriptor. A number says `air.indirect_constant` there
 * (what Metal's constantDataAtIndex: writes): its bytes are the set's own. And
 * a member whose own type is a STRUCT has the key `air.struct_type_info` and
 * that struct's table before its five fields, and its number in the set where
 * the descriptor would be: its members are members of the set, at its offset
 * plus their own and at its number plus theirs, which is how Metal numbers
 * them (iOS 27.3's VFX shaders have both).
 */
struct reader {
   struct air_ctx *c;
   struct air_argbuf *ab;
   /* where the struct that is being read begins, and what its first member's number is */
   uint64_t offset, id;
   const struct air_type *type;   /* the module's own declaration of it, or NULL */
};

/* no set of Apple's is near this; the sums below cannot run over for what is less */
#define MAX_ARGBUF_BYTES (1u << 20)

struct member_fields {
   uint64_t offset, size;      /* the size of one element ... */
   uint64_t count;             /* ... of so many */
   const char *type_name, *name;
};

static const char *
set_name(const struct air_argbuf *ab)
{
   return ab->name ? ab->name : "unnamed";
}

static bool
read_fields(const struct air_md *sti, unsigned i, struct member_fields *f)
{
   f->type_name = md_str(sti, i + 3);
   f->name = md_str(sti, i + 4);
   if (!md_int(sti, i, &f->offset) || !md_int(sti, i + 1, &f->size) || !md_int(sti, i + 2, &f->count) ||
       !f->type_name || !f->name)
      return false;
   f->count = MAX2(f->count, 1);
   return f->offset <= MAX_ARGBUF_BYTES && f->size <= MAX_ARGBUF_BYTES && f->count <= MAX_ARGBUF_BYTES;
}

static struct air_argbuf_member *
add_member(const struct reader *r, const struct member_fields *f, uint64_t id, const struct air_md *node)
{
   struct air_argbuf *ab = r->ab;
   ab->members = reralloc(r->c->mem_ctx, ab->members, struct air_argbuf_member, ab->num_members + 1);
   struct air_argbuf_member *m = &ab->members[ab->num_members++];
   *m = (struct air_argbuf_member) {
      .offset = r->offset + f->offset, .size = (unsigned)(f->size * f->count), .metal_id = (unsigned)(r->id + id),
      .index = ~0u, .name = f->name, .type_name = f->type_name, .node = node,
   };
   return m;
}

/* The member of the module's struct type that starts at byte OFF, or NULL: by
 * the offset and not by its place, since a struct with a number in it is a
 * packed one whose padding is members of its own (`<{ float, [12 x i8], <4 x
 * float>, ... }>`) that the metadata does not have. */
static const struct air_type *
declared_member(struct air_ctx *c, const struct air_type *st, uint64_t off)
{
   for (unsigned k = 0; k < st->num_members; k++)
      if (air_struct_member_offset(c->m, st, k) == off && air_type_alloc_size(c->m, st->members[k]) > 0)
         return st->members[k];
   return NULL;
}

/* What the module's struct type has where the metadata says a member is: NULL in
 * *OUT when the module declares no such type (iOS 27's compiler leaves one out
 * whose members are read by their offsets alone). False, with the error set:
 * the two disagree. */
static bool
check_declared(const struct reader *r, const struct member_fields *f, const struct air_type **out)
{
   *out = NULL;
   if (!r->type)
      return true;
   *out = declared_member(r->c, r->type, f->offset);
   const uint64_t size = *out ? air_type_alloc_size(r->c->m, *out) : 0;
   if (size == f->size * f->count)
      return true;
   return air_error(r->c, "interface: member %s of the argument buffer %s is %u bytes "
                          "at byte %u, and the module's struct type puts %u bytes "
                          "there", f->name, set_name(r->ab), (unsigned)(f->size * f->count),
                    (unsigned)f->offset, (unsigned)size);
}

/* The pointer a texture or a sampler is in a struct type: inside the one-field
 * `metal::texture2d` / `metal::sampler` wrapper the CoreImage stitched
 * functions take (section 7.8), and inside `metal::array` when there are more.
 * Keyed on Apple's own names, as the library wrapper is: "a struct with one
 * pointer in it" would quietly accept anything shaped alike. */
static const struct air_type *
wrapped_handle(const struct air_type *t)
{
   bool metal = false;
   while (t->kind == AIR_TYPE_ARRAY || t->kind == AIR_TYPE_STRUCT) {
      if (t->kind == AIR_TYPE_ARRAY) {
         t = t->elem;
         continue;
      }
      if (t->num_members != 1)
         return NULL;
      metal = t->name && !strncmp(t->name, "struct.metal::", 14);
      t = t->members[0];
   }
   return metal && t->kind == AIR_TYPE_POINTER ? t : NULL;
}

/* Which kind a buffer member is: 1 a device buffer, 2 a constant one. The struct
 * type says it where there is one -- a frontend that reused the
 * direct-argument path unchanged would read air.address_space, which older
 * modules do not write on a member -- and the metadata where there is none. */
static bool
buffer_space(const struct reader *r, const struct member_fields *f, const struct air_md *desc,
             const struct air_type *mt, unsigned *space)
{
   uint64_t said = 0;
   if (mt && mt->kind != AIR_TYPE_POINTER)
      return air_error(r->c, "interface: the buffer member %s of the argument buffer "
                             "%s is not a device or constant pointer in the module's "
                             "struct type", f->name, set_name(r->ab));
   if (mt)
      said = mt->addrspace;
   else
      md_key_int(desc, "air.address_space", &said);
   if (said != 1 && said != 2)
      return air_error(r->c, "interface: nothing says whether the buffer member %s of the "
                             "argument buffer %s is a device or a constant one", f->name,
                       set_name(r->ab));
   *space = (unsigned)said;
   return true;
}

/* A buffer, a texture or a sampler: eight bytes of the set, or eight for each of
 * an array of them, which are members of their own with numbers one after the
 * other. */
static bool
read_descriptors(const struct reader *r, const struct member_fields *f, const struct air_md *desc, uint64_t id)
{
   struct air_ctx *c = r->c;
   const bool is_buffer = md_key(desc, "air.buffer") >= 0;
   const bool is_texture = md_key(desc, "air.texture") >= 0;
   const bool is_sampler = md_key(desc, "air.sampler") >= 0;
   const struct air_type *mt = NULL;
   if (is_buffer + is_texture + is_sampler != 1) {
      const char *what = descriptor_kind_key(desc);
      return air_error(c, "interface: member %s of the argument buffer %s is %s, and "
                          "this frontend binds a buffer, a texture or a sampler",
                       f->name, set_name(r->ab),
                       is_buffer + is_texture + is_sampler > 1
                          ? "more than one kind at once"
                          : what ? what : "a kind this translator does not know");
   }
   if (f->count > AIR_MAX_ARGBUF_ARRAY || f->size != 8)
      return air_error(c, "interface: member %s of the argument buffer %s is %u "
                          "descriptors of %u bytes", f->name, set_name(r->ab),
                       (unsigned)f->count, (unsigned)f->size);
   if (!check_declared(r, f, &mt))
      return false;

   struct air_argbuf_member like = {
      .read = md_key(desc, "air.read") >= 0 || md_key(desc, "air.read_write") >= 0 ||
              md_key(desc, "air.sample") >= 0,
      .write = md_key(desc, "air.write") >= 0 || md_key(desc, "air.read_write") >= 0,
   };
   if (is_buffer) {
      while (mt && mt->kind == AIR_TYPE_ARRAY)
         mt = mt->elem;
      if (!buffer_space(r, f, desc, mt, &like.addrspace))
         return false;
      like.kind = like.addrspace == 1 ? AIR_RESOURCE_DEVICE_BUFFER : AIR_RESOURCE_CONSTANT_BUFFER;
   } else {
      const struct air_type *handle = mt ? wrapped_handle(mt) : NULL;
      if (mt && !handle)
         return air_error(c, "interface: the %s member %s of the argument buffer %s is "
                             "not one of Apple's one-field metal:: wrappers in the "
                             "module's struct type", is_sampler ? "sampler" : "texture",
                          f->name, set_name(r->ab));
      like.addrspace = handle ? handle->addrspace : 0;
      like.kind = is_sampler ? AIR_RESOURCE_SAMPLER : like.write ? AIR_RESOURCE_IMAGE : AIR_RESOURCE_TEXTURE;
   }
   for (unsigned i = 0; i < f->count; i++) {
      const struct member_fields one = { .offset = f->offset + 8 * i, .size = 8, .count = 1, .type_name = f->type_name, .name = f->name };
      struct air_argbuf_member *m = add_member(r, &one, id + i, desc);
      m->read = like.read;
      m->write = like.write;
      m->addrspace = like.addrspace;
      m->kind = like.kind;
   }
   return true;
}

static bool
read_member(const struct reader *r, const struct member_fields *f, const struct air_md *desc)
{
   struct air_ctx *c = r->c;
   uint64_t id = 0;

   /* A set inside a set. The member's descriptor would have a member table
    * of its own, reached through a pointer LOADED out of this one and then
    * walked -- which is the general pointer model and not this one.
    */
   if (md_key(desc, "air.indirect_buffer") >= 0)
      return air_error(c, "interface: member %s of the argument buffer %s is itself an "
                          "argument buffer", f->name, set_name(r->ab));
   const int at = md_key(desc, "air.location_index");
   if (at < 0 || !md_int(desc, at + 1, &id))
      return air_error(c, "interface: member %s of the argument buffer %s has no "
                          "air.location_index", f->name, set_name(r->ab));
   if (md_key(desc, "air.indirect_constant") < 0)
      return read_descriptors(r, f, desc, id);

   const struct air_type *mt = r->type ? declared_member(c, r->type, f->offset) : NULL;
   if (mt && air_type_holds_pointer(mt))
      return air_error(c, "interface: the number %s of the argument buffer %s is a pointer in "
                          "the module's struct type", f->name, set_name(r->ab));
   add_member(r, f, id, desc)->data = true;
   r->ab->has_data = true;
   return true;
}

static bool read_members(const struct reader *r, const struct air_md *sti);

static uint64_t
past_last_id(const struct air_argbuf *ab)
{
   return ab->num_members ? ab->members[ab->num_members - 1].metal_id + 1 : 0;
}

/* a member that is a struct: its table, the five fields, and its number */
static bool
read_struct_member(const struct reader *r, const struct air_md *sti, unsigned i)
{
   struct member_fields f;
   uint64_t id = 0;
   const struct air_type *mt;
   const struct air_md *table = i + 1 < sti->num_ops ? sti->ops[i + 1] : NULL;
   const char *key = md_str(sti, i + 7);
   if (!read_fields(sti, i + 2, &f) || !key || strcmp(key, "air.indirect_argument") ||
       !md_int(sti, i + 8, &id) || !table || table->kind != AIR_MD_NODE)
      return air_error(r->c, "interface: a member of the argument buffer %s is a struct "
                             "described in a shape this translator does not read", set_name(r->ab));
   if (!check_declared(r, &f, &mt))
      return false;
   if (mt && mt->kind == AIR_TYPE_ARRAY && f.count > 1)
      mt = mt->elem;
   if (mt && mt->kind != AIR_TYPE_STRUCT)
      return air_error(r->c, "interface: the struct %s of the argument buffer %s is none in the "
                             "module's struct type", f.name, set_name(r->ab));
   for (unsigned k = 0; k < f.count; k++) {
      /* the elements' numbers go on where the one before them ends */
      const struct reader inner = { .c = r->c, .ab = r->ab, .offset = r->offset + f.offset + f.size * k,
                                    .id = k ? past_last_id(r->ab) : r->id + id, .type = mt };
      if (!read_members(&inner, table))
         return false;
      if (r->ab->num_members > AIR_MAX_ARGBUF_ARRAY)
         return air_error(r->c, "interface: the argument buffer %s has too many members", set_name(r->ab));
   }
   return true;
}

/* The struct type may have more than the metadata names -- padding, and what the module has after the set's own size -- but no
 * pointer in the set */
static bool
check_covered(const struct reader *r, const struct air_md *sti)
{
   for (unsigned k = 0; r->type && k < r->type->num_members; k++) {
      const uint64_t off = air_struct_member_offset(r->c->m, r->type, k);
      bool named = !air_type_holds_pointer(r->type->members[k]) || (r->ab->size && r->offset + off >= r->ab->size);
      for (unsigned i = 0; i < sti->num_ops && !named;) {
         const char *key = md_str(sti, i);
         const bool is_struct = key && !strcmp(key, "air.struct_type_info");
         uint64_t at = 0;
         named = md_int(sti, is_struct ? i + 2 : i, &at) && at == off;
         i += is_struct ? 9 : 7;
      }
      if (!named)
         return air_error(r->c, "interface: the struct type of the argument buffer %s has a pointer at "
                                "byte %u that the metadata does not name", set_name(r->ab), (unsigned)off);
   }
   return true;
}

static bool
read_members(const struct reader *r, const struct air_md *sti)
{
   for (unsigned i = 0; i < sti->num_ops;) {
      struct member_fields f;
      const char *lead = md_str(sti, i);
      if (lead && !strcmp(lead, "air.struct_type_info")) {
         if (!read_struct_member(r, sti, i))
            return false;
         i += 9;
         continue;
      }
      if (!read_fields(sti, i, &f))
         return air_error(r->c, "interface: a member of the argument buffer %s is "
                                "described by %s and not by five fields and a descriptor",
                          set_name(r->ab), lead ? lead : "something this translator cannot read");
      const char *key = md_str(sti, i + 5);
      const struct air_md *desc = key && !strcmp(key, "air.indirect_argument") && i + 6 < sti->num_ops ? sti->ops[i + 6] : NULL;
      if (!desc || desc->kind != AIR_MD_NODE)
         return air_error(r->c, "interface: member %s of the argument buffer %s is followed "
                                "by %s and not by an air.indirect_argument descriptor",
                          f.name, set_name(r->ab), key ? key : "nothing");
      if (!read_member(r, &f, desc))
         return false;
      i += 7;
   }
   return check_covered(r, sti);
}

/* Metal's argument buffer: `air.indirect_buffer`, one struct of descriptors
 * bound at one buffer index, which is how a Vulkan descriptor set reaches
 * Metal through SPIRV-Cross and how an MSL `[[id(n)]]` struct reaches it from
 * Metal itself. 7 620 of Resident Evil 4's 7 879 modules have one and 0 of
 * iOS 16.5's 671 do, so this is the one interface word that is invisible from
 * Apple's own libraries and is 97% of a game (docs/air.md section 8.2).
 *
 * The parameter does not become a buffer to read: it becomes a pointer of its
 * own class, and the member table built here is what a load through it
 * resolves against (air_argbuf_load). No address, no descriptor indirection, and
 * nothing of the `32bit_index_offset` model the rest of the frontend is built
 * on changes.
 */
bool
air_translate_argbuf(struct air_ctx *c, const struct air_md *node, unsigned param)
{
   const char *name = md_key_str(node, "air.arg_name");
   const char *tn = md_key_str(node, "air.arg_type_name");

   int li = md_key(node, "air.location_index");
   uint64_t set_index = 0, span = 1, size = 0;
   if (li < 0 || !md_int(node, li + 1, &set_index))
      return air_error(c, "interface: an argument buffer (%s) with no air.location_index",
                       name ? name : "unnamed");
   if (md_int(node, li + 2, &span) && span != 1)
      return air_error(c, "interface: an argument buffer (%s) spanning %u buffer indices",
                       name ? name : "unnamed", (unsigned)span);
   /* a pointer to a set and not a reference to one has no size of a buffer, but one of its type */
   if (!md_key_int(node, "air.buffer_size", &size))
      md_key_int(node, "air.arg_type_size", &size);

   const struct air_md *sti = md_key_node(node, "air.struct_type_info");
   if (!sti)
      return air_error(c, "interface: an argument buffer (%s) with no "
                          "air.struct_type_info, so nothing says what is in it",
                       name ? name : "unnamed");

   const struct air_type *st = NULL;
   if (tn) {
      char *sname = ralloc_asprintf(c->mem_ctx, "struct.%s", tn);
      st = named_struct(c->m, sname);
   }

   /* Two sets at one Metal buffer index would have one record at draw time and
    * two sets of members wanting it. */
   for (unsigned i = 0; i < c->num_argbufs; i++)
      if (c->argbufs[i].metal_index == set_index)
         return air_error(c, "interface: two argument buffers at buffer index %u (%s and "
                             "%s)", (unsigned)set_index,
                          c->argbufs[i].name ? c->argbufs[i].name : "unnamed",
                          name ? name : "unnamed");

   c->argbufs = reralloc(c->mem_ctx, c->argbufs, struct air_argbuf, c->num_argbufs + 1);
   struct air_argbuf *ab = &c->argbufs[c->num_argbufs];
   uint64_t space = 2;
   md_key_int(node, "air.address_space", &space);
   *ab = (struct air_argbuf) {
      .metal_index = (unsigned)set_index, .size = (unsigned)size, .param = param,
      .name = name, .type_name = tn, .node = node, .device = space == 1,
   };
   const struct reader r = { .c = c, .ab = ab, .type = st };
   if (!read_members(&r, sti))
      return false;
   /* What the runtime's encoder lays out, and what a shader reads past the end of its buffer otherwise */
   for (unsigned k = 0; k < ab->num_members; k++)
      if (ab->members[k].offset + ab->members[k].size > size)
         return air_error(c, "interface: the argument buffer %s is %u bytes, and its member %s ends "
                             "at byte %u", set_name(ab), (unsigned)size, ab->members[k].name,
                          (unsigned)(ab->members[k].offset + ab->members[k].size));

   struct air_ptr p = { .class = AIR_PTR_ARGBUF, .binding = c->num_argbufs++ };
   c->params[param] = air_val_ptr(c, p);
   return true;
}

/* -- bindings -- */

/* The flat per-kind index of a member of an argument buffer, and its air_resource.
 *
 * Why this is a decision and not a transcription: a member's own
 * `air.location_index` is Metal's `[[id(n)]]`, which is per set, so set 0's
 * member 0 and set 1's member 0 both say 0 and 237 of Resident Evil 4's
 * modules have two sets. Counting on from what is bound gives each member a
 * binding of its own, and `argbuf_set` / `argbuf_id` on the resource keep the
 * Metal name the application uses -- the runtime binds by the first and the
 * application names by the second.
 *
 * A shader that is translated binds a member at the first load of it: VFX's
 * particle shaders have forty textures within reach and read a few of them.
 * That is behind every direct argument and every `constexpr sampler` of the
 * module, which are known by then. Only a translation that is asked for the
 * interface alone lists all of them (air_allocate_argbufs).
 */
static enum air_resource_kind
binding_space(enum air_resource_kind kind)
{
   return kind == AIR_RESOURCE_DEVICE_BUFFER ? AIR_RESOURCE_CONSTANT_BUFFER :
          kind == AIR_RESOURCE_IMAGE ? AIR_RESOURCE_TEXTURE : kind;
}

static unsigned
next_index(const struct air_ctx *c, enum air_resource_kind kind)
{
   unsigned next = 0;
   for (unsigned i = 0; i < c->info->num_resources; i++)
      if (binding_space(c->info->resources[i].kind) == binding_space(kind))
         next = MAX2(next, c->info->resources[i].index + 1);
   /* the numbers of the sets themselves are taken too: Metal's index of the buffer they are in */
   for (unsigned i = 0; binding_space(kind) == AIR_RESOURCE_CONSTANT_BUFFER && i < c->num_argbufs; i++)
      next = MAX2(next, c->argbufs[i].metal_index + 1);
   return next;
}

static bool
bind_member(struct air_ctx *c, const struct air_argbuf *ab, struct air_argbuf_member *m)
{
   if (m->index != ~0u)
      return true;
   m->index = next_index(c, m->kind);
   struct air_resource *r = air_add_resource(c, m->kind, m->index, 0, m->read, m->write, ab->param, m->node);
   if (!r)
      return false;   /* air_add_resource has said why */
   r->argbuf_set = ab->metal_index;
   r->argbuf_id = m->metal_id;
   r->argbuf_offset = (unsigned)m->offset;
   r->type_name = m->type_name;   /* the descriptor has none of its own */
   return true;
}

/* The set as the buffer it is in, for the numbers among its members: at Metal's own index for it, like any other */
static bool
bind_data(struct air_ctx *c, struct air_argbuf *ab)
{
   if (!ab->data_bound)
      ab->data_bound = air_add_resource(c, ab->device ? AIR_RESOURCE_DEVICE_BUFFER : AIR_RESOURCE_CONSTANT_BUFFER,
                                        ab->metal_index, ab->size, true, ab->device, ab->param, ab->node) != NULL;
   return ab->data_bound;
}

void
air_allocate_argbufs(struct air_ctx *c)
{
   for (unsigned s = 0; s < c->num_argbufs; s++) {
      struct air_argbuf *ab = &c->argbufs[s];
      if (ab->has_data && !bind_data(c, ab))
         return;
      for (unsigned k = 0; k < ab->num_members; k++)
         if (!ab->members[k].data && !bind_member(c, ab, &ab->members[k]))
            return;
   }
}

/* -- what a pointer into one means -- */

static const struct air_argbuf_member *
number_at(const struct air_argbuf *ab, uint64_t off)
{
   for (unsigned i = 0; i < ab->num_members; i++)
      if (ab->members[i].data && off >= ab->members[i].offset && off - ab->members[i].offset < ab->members[i].size)
         return &ab->members[i];
   return NULL;
}

/* PTR, which points at a number of a set, as a pointer into the buffer the set
 * is in. An offset known only when the shader runs can only mean one: no
 * descriptor is chosen by address. False: it points at a descriptor. */
bool
air_argbuf_number(struct air_ctx *c, struct air_ptr *ptr)
{
   struct air_argbuf *ab = &c->argbufs[ptr->binding];
   const bool known = !ptr->offset || nir_src_is_const(nir_src_for_ssa(ptr->offset));
   const uint64_t off = known && ptr->offset ? nir_src_as_uint(nir_src_for_ssa(ptr->offset)) : 0;
   if (!ab->has_data || (known && !number_at(ab, off)) || !bind_data(c, ab))
      return false;
   ptr->class = ab->device ? AIR_PTR_SSBO : AIR_PTR_UBO;
   ptr->binding = ab->metal_index;
   return true;
}

static struct air_argbuf_member *
descriptor_at(const struct air_argbuf *ab, uint64_t off)
{
   for (unsigned i = 0; i < ab->num_members; i++)
      if (ab->members[i].offset == off && !ab->members[i].data)
         return &ab->members[i];
   return NULL;
}

/* A member as the pointer a load of TYPE gives; NULL with the error set */
static struct air_val *
member_pointer(struct air_ctx *c, const struct air_argbuf *ab, struct air_argbuf_member *m, const struct air_type *type)
{
   /* A resource's eight bytes read as a number: the runtime's handle, which means nothing to a driver that
    * binds by index. An i64 is let through: iOS 27's compiler loads a texture member so, to make it a pointer
    * again behind a `select` (inttoptr). */
   const bool as_integer = type->kind == AIR_TYPE_INT && type->bits == 64;
   if (type->kind != AIR_TYPE_POINTER && !as_integer)
      return air_error(c, "instruction: a load of a value out of the argument buffer %s, whose "
                          "member %s at byte %u is a resource and has no bytes to read",
                       set_name(ab), m->name, (unsigned)m->offset), NULL;

   /* The address space of the pointer the shader LOADS, against the one the
    * module's struct type declares for that member. The two come from
    * different records -- the load instruction's own result type and the
    * module's type table -- and either one alone would bind a constant buffer
    * as a device buffer without a word if it were wrong. (0: a texture or a
    * sampler of a set whose type the module does not declare.)
    */
   if (!as_integer && m->addrspace != 0 && type->addrspace != m->addrspace)
      return air_error(c, "instruction: a pointer in address space %u loaded from member %s of "
                          "the argument buffer %s, which the module's struct type puts in "
                          "address space %u", type->addrspace, m->name, set_name(ab), m->addrspace), NULL;
   if (!bind_member(c, ab, m))
      return NULL;

   struct air_ptr p = { .binding = m->index, .pointee = as_integer ? NULL : type->elem };
   switch (m->kind) {
   case AIR_RESOURCE_CONSTANT_BUFFER: p.class = AIR_PTR_UBO; break;
   case AIR_RESOURCE_DEVICE_BUFFER:   p.class = AIR_PTR_SSBO; break;
   case AIR_RESOURCE_SAMPLER:         p.class = AIR_PTR_SAMPLER; break;
   case AIR_RESOURCE_IMAGE:
      p.class = AIR_PTR_TEXTURE;
      p.is_image = true;
      break;
   default:
      p.class = AIR_PTR_TEXTURE;
      break;
   }
   return air_val_ptr(c, p);
}

/* what is added to the rest of an offset whatever the rest is: where an array that is indexed begins */
static uint64_t
known_part(nir_def *def)
{
   const nir_alu_instr *alu = nir_def_as_alu_or_null(def);
   if (nir_src_is_const(nir_src_for_ssa(def)))
      return nir_src_as_uint(nir_src_for_ssa(def));
   if (!alu || alu->op != nir_op_iadd)
      return 0;
   return known_part(alu->src[0].src.ssa) + known_part(alu->src[1].src.ssa);
}

/* One of an array of descriptors, by a number the shader works out: every element is bound, and the one chosen */
static struct air_val *
chosen_member(struct air_ctx *c, struct air_argbuf *ab, nir_def *off, const struct air_type *type)
{
   const struct air_argbuf_member *start = descriptor_at(ab, known_part(off));
   struct air_val *v = NULL;
   for (unsigned i = 0; start && i < ab->num_members && !c->error[0]; i++) {
      struct air_argbuf_member *m = &ab->members[i];
      if (m->data || m->node != start->node)
         continue;
      struct air_val *one = member_pointer(c, ab, m, type);
      v = !v || !one ? one : air_choose(c, nir_ieq_imm(&c->b, off, m->offset), one, v);
   }
   if (!v)
      air_error(c, "instruction: a load through the argument buffer %s at an offset "
                   "that is not constant, which is a descriptor chosen at run time",
                set_name(ab));
   return v;
}

/* A load of a pointer through an argument-buffer pointer RESOLVES instead of
 * loading: the byte offset names a member, and the member's descriptor names a
 * binding.
 *
 * Keying on the byte offset rather than on the member number is what makes the
 * three shapes SPIRV-Cross emits one case. A buffer member is the pointer
 * itself; a texture or sampler member is a one-field wrapper, and the
 * `getelementptr` into that wrapper adds zero bytes -- so the texture shape
 * resolves by the same lookup as the buffer shape, with nothing special about
 * it and no second path to keep right.
 */
static struct air_val *
resolve(struct air_ctx *c, struct air_ptr ptr, const struct air_type *type)
{
   struct air_argbuf *ab = &c->argbufs[ptr.binding];
   if (ptr.offset && !nir_src_is_const(nir_src_for_ssa(ptr.offset)))
      return chosen_member(c, ab, ptr.offset, type);
   const uint64_t off = ptr.offset ? nir_src_as_uint(nir_src_for_ssa(ptr.offset)) : 0;
   struct air_argbuf_member *m = descriptor_at(ab, off);
   if (!m)
      return air_error(c, "instruction: a load from byte %u of the argument buffer %s, which "
                          "declares no member there", (unsigned)off, set_name(ab)), NULL;
   return member_pointer(c, ab, m, type);
}

struct air_val *
air_argbuf_load(struct air_ctx *c, struct air_ptr ptr, const struct air_type *type, unsigned align)
{
   struct air_ptr number = ptr;
   if (type->kind != AIR_TYPE_POINTER && air_argbuf_number(c, &number)) {
      nir_def *v = air_load_ptr(c, number, type, align);
      return v ? air_val_ssa(c, v) : NULL;
   }
   return c->error[0] ? NULL : resolve(c, ptr, type);
}
