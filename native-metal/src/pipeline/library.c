/* SPDX-License-Identifier: MIT */
/* Libraries and their functions. */
#include "pipeline/pipeline.h"

/* A library made from these bytes is the built-in one (shaders written with nir_builder, src/shaders.c); any other
 * bytes are a metallib or, with nmb_library_new's air flag, one bare AIR module (src/air.c). */
const char mmd_builtin_magic[] = MM_BUILTIN_LIBRARY;
static const struct {
   const char *name;
   enum mm_builtin_shader kind;
   uint64_t type; /* MTLFunctionType */
} mmd_builtins[] = {
   {"mm_vs_pos_uv", MM_VS_POS_UV, 1},
   {"mm_fs_textured", MM_FS_TEXTURED, 2},
   {"mm_fs_solid", MM_FS_SOLID, 2},
};

NmbLibrary *
mmd_library_new(NmbDevice *d, const void *bytes, size_t length, bool air)
{
   NmbLibrary *l = calloc(1, sizeof(*l));
   if (!l) {
      MMD_REFUSE("mali-metal: out of memory");
      return NULL;
   }
   l->device = d;
   if (!bytes || length != sizeof(mmd_builtin_magic) - 1 || memcmp(bytes, mmd_builtin_magic, length) != 0) {
      MMD_CALL();
      if (!(l->air = mm_air_library_new(bytes, length, air))) {
         free(l);
         return NULL;
      }
      mm_set_call(NULL);
   }
   return l;
}

void
mmd_library_release(NmbLibrary *l)
{
   if (l)
      mm_air_library_destroy(l->air);
   free(l);
}

uint32_t
mmd_library_function_count(const NmbLibrary *l)
{
   if (l->air)
      return mm_air_library_count(l->air);
   return sizeof(mmd_builtins) / sizeof(mmd_builtins[0]);
}

size_t
mmd_library_function_name(const NmbLibrary *l, uint32_t index, char *out, size_t size)
{
   if (index >= mmd_library_function_count(l))
      return 0;
   const char *n = l->air ? mm_air_library_name(l->air, index) : mmd_builtins[index].name;
   if (out && size) {
      strncpy(out, n, size - 1);
      out[size - 1] = 0;
   }
   return strlen(n);
}

NmbFunction *
mmd_function_new(NmbLibrary *l, const char *name)
{
   if (l->air) {
      NmbFunction *f = calloc(1, sizeof(*f));
      if (!f) {
         MMD_REFUSE("mali-metal: out of memory");
         return NULL;
      }
      MMD_CALL();
      if (!(f->air = mm_air_function_new(l->air, name))) {
         free(f);
         return NULL;
      }
      mm_set_call(NULL);
      f->type = mm_air_function_type(f->air);
      return f;
   }
   for (uint32_t i = 0; i < mmd_library_function_count(l); i++) {
      if (name && strcmp(name, mmd_builtins[i].name) == 0) {
         NmbFunction *f = calloc(1, sizeof(*f));
         if (!f) {
            MMD_REFUSE("mali-metal: out of memory");
            return NULL;
         }
         f->kind = mmd_builtins[i].kind;
         f->type = mmd_builtins[i].type;
         return f;
      }
   }
   MMD_REFUSE("mali-metal: no function \"%s\" in the library", name ? name : "(null)");
   return NULL;
}

/* newFunctionWithName:constantValues:error: and newFunctionWithDescriptor:error: (its constant values; a specialized
 * name is only a label, and options ask nothing a render function needs here). */
NmbFunction *
mmd_function_new_specialized(NmbLibrary *l, const char *name, const struct NmbConstant *constants, uint32_t count)
{
   if (!l->air) {
      MMD_REFUSE("mali-metal: not supported: function constants for the built-in functions");
      return NULL;
   }
   if (count > 256) {
      MMD_REFUSE("mali-metal: not supported: %u function constant values", count);
      return NULL;
   }
   struct mm_function_constant *v = calloc(count ? count : 1, sizeof(*v));
   NmbFunction *f = calloc(1, sizeof(*f));
   if (!v || !f) {
      free(v);
      free(f);
      MMD_REFUSE("mali-metal: out of memory");
      return NULL;
   }
   for (uint32_t i = 0; i < count; i++) {
      const struct NmbConstant *c = &constants[i];
      if (c->length > sizeof(v[i].bytes) || (c->length && !c->bytes) || c->index > UINT32_MAX || c->type > UINT32_MAX) {
         MMD_REFUSE("mali-metal: not supported: function constant %u (%llu bytes of type %llu)", i,
                    (unsigned long long)c->length, (unsigned long long)c->type);
         free(v);
         free(f);
         return NULL;
      }
      v[i].index = (uint32_t)c->index;
      v[i].name = c->name;
      v[i].type = (uint32_t)c->type;
      if (c->length)
         memcpy(v[i].bytes, c->bytes, c->length);
   }
   MMD_CALL();
   f->air = mm_air_function_specialize(l->air, name, v, count);
   free(v);
   if (!f->air) {
      free(f);
      return NULL;
   }
   mm_set_call(NULL);
   f->type = mm_air_function_type(f->air);
   return f;
}

NmbFunction *
mmd_function_new_with_descriptor(NmbLibrary *l, const char *name, const char *specialized_name, uint64_t options,
                                 const struct NmbConstant *constants, uint32_t count, bool has_constants)
{
   (void)specialized_name;
   if (options & ~1ull) { /* MTLFunctionOptionCompileToBinary: compiled at pipeline creation anyway */
      MMD_REFUSE("mali-metal: not supported: function options 0x%llx", (unsigned long long)options);
      return NULL;
   }
   return has_constants ? mmd_function_new_specialized(l, name, constants, count) : mmd_function_new(l, name);
}

void
mmd_function_release(NmbFunction *f)
{
   if (f)
      mm_air_function_destroy(f->air);
   free(f);
}

uint64_t
mmd_function_type(const NmbFunction *f)
{
   return f->type;
}

const struct mm_air_function *
mm_function_air(const struct NmbFunction *f)
{
   return f ? f->air : NULL;
}
