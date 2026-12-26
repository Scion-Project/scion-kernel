/* SPDX-License-Identifier: MIT */
/* What a translated function takes out of argument buffers (mm_argbuf.h). */
#include <string.h>

#include "mm_argbuf.h"
#include "mm_log.h"

#include "nir_air.h"

/* The table a member's slot is in, and how long that is */
static bool
mm_argbuf_slot(const struct air_resource *r, uint8_t *kind, unsigned *room, const char **name)
{
   switch (r->kind) {
   case AIR_RESOURCE_CONSTANT_BUFFER:
   case AIR_RESOURCE_DEVICE_BUFFER:
      *kind = MM_ARGBUF_BUFFER, *room = MM_MAX_BUFFERS, *name = "buffer";
      return true;
   case AIR_RESOURCE_TEXTURE:
   case AIR_RESOURCE_IMAGE:
      *kind = MM_ARGBUF_TEXTURE, *room = MM_MAX_TEXTURES, *name = "texture";
      return true;
   case AIR_RESOURCE_SAMPLER:
      *kind = MM_ARGBUF_SAMPLER, *room = MM_MAX_SAMPLERS, *name = "sampler";
      return true;
   default:
      return false;
   }
}

static uint8_t
mm_argbuf_shape_of(const char *type)
{
   if (type && strstr(type, "texture3d"))
      return MM_ARGBUF_3D;
   return type && (strstr(type, "texturecube") || strstr(type, "depthcube")) ? MM_ARGBUF_CUBE : MM_ARGBUF_2D;
}

bool
mm_argbuf_take(struct mm_argbuf *out, const char *function, const struct air_shader_info *info)
{
   memset(out, 0, sizeof(*out));
   for (unsigned i = 0; i < info->num_resources; i++) {
      const struct air_resource *r = &info->resources[i];
      const char *name;
      uint8_t kind;
      unsigned room;
      if (r->argbuf_set == ~0u || !mm_argbuf_slot(r, &kind, &room, &name))
         continue;
      if (r->index >= room || r->argbuf_set >= MM_MAX_BUFFERS || out->count == MM_ARGBUF_MOST) {
         mm_set_error(MM_DRIVER ": not supported: function %s: %s %u, out of an argument buffer (0..%u)", function, name,
                      r->index, room - 1);
         return false;
      }
      out->member[out->count++] = (struct mm_argbuf_member){
         .set = (uint8_t)r->argbuf_set, .kind = kind, .index = (uint8_t)r->index,
         .shape = mm_argbuf_shape_of(r->type_name), .offset = r->argbuf_offset,
      };
   }
   return true;
}
