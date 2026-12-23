/* SPDX-License-Identifier: MIT */
/* Compiled shaders on disk. An entry is a header, the back end's two records (its compiler's of the shader, and the
 * varying layout) and the code, with a BLAKE3 hash of them that is checked on every load: one that does not match is a
 * miss, and is written again. A write goes to a temporary file renamed into place, so a reader never sees half of one. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mesa/shader_cache.h"
#include "mm_log.h"
#include "mm_shader.h"

static const char mm_cache_magic[8] = "mmshade1";

struct mm_cache_header {
   char magic[8];
   uint32_t version, info_size, layout_size, code_size;
   blake3_hash key;
   blake3_hash sum; /* of what follows the header */
};

void
mm_shader_cache_open(struct mm_shader_cache *c, const char *dir)
{
   c->dir[0] = 0;
   if (!dir || !*dir)
      return;
   char path[sizeof(c->dir)];
   if (snprintf(path, sizeof(path), "%s/%s", dir, c->driver) >= (int)sizeof(path))
      return;
   if (mkdir(path, 0755) != 0 && errno != EEXIST)
      return;
   memcpy(c->dir, path, sizeof(path));
}

static void
mm_cache_path(const struct mm_shader_cache *c, const blake3_hash key, char *out, size_t size)
{
   char hex[BLAKE3_HEX_LEN];
   _mesa_blake3_format(hex, key);
   snprintf(out, size, "%s/%s.bin", c->dir, hex);
}

bool
mm_shader_cache_load(struct mm_shader_cache *c, const blake3_hash key, void *info, void *layout,
                     struct util_dynarray *code)
{
   if (!c->dir[0])
      return false;
   char path[600];
   mm_cache_path(c, key, path, sizeof(path));
   FILE *f = fopen(path, "rb");
   if (!f)
      return false;
   struct mm_cache_header h;
   bool ok = fread(&h, sizeof(h), 1, f) == 1 && !memcmp(h.magic, mm_cache_magic, sizeof(h.magic)) &&
             h.version == c->version && h.info_size == c->info_size && h.layout_size == c->layout_size &&
             h.code_size > 0 && h.code_size < (64u << 20) && !memcmp(h.key, key, sizeof(blake3_hash));
   void *code_bytes = ok ? malloc(h.code_size) : NULL;
   ok = ok && code_bytes && fread(info, c->info_size, 1, f) == 1 && fread(layout, c->layout_size, 1, f) == 1 &&
        fread(code_bytes, h.code_size, 1, f) == 1 && fgetc(f) == EOF;
   fclose(f);
   if (ok) {
      struct mesa_blake3 b;
      blake3_hash sum;
      _mesa_blake3_init(&b);
      _mesa_blake3_update(&b, info, c->info_size);
      _mesa_blake3_update(&b, layout, c->layout_size);
      _mesa_blake3_update(&b, code_bytes, h.code_size);
      _mesa_blake3_final(&b, sum);
      ok = !memcmp(sum, h.sum, sizeof(sum));
   }
   if (ok) {
      util_dynarray_append_array(code, uint8_t, code_bytes, h.code_size);
      c->hits++;
   } else {
      memset(info, 0, c->info_size);
      memset(layout, 0, c->layout_size);
   }
   free(code_bytes);
   return ok;
}

void
mm_shader_cache_store(struct mm_shader_cache *c, const blake3_hash key, const void *info, const void *layout,
                      const struct util_dynarray *code)
{
   if (!c->dir[0])
      return;
   struct mm_cache_header h = {
      .version = c->version,
      .info_size = c->info_size,
      .layout_size = c->layout_size,
      .code_size = code->size,
   };
   memcpy(h.magic, mm_cache_magic, sizeof(h.magic));
   memcpy(h.key, key, sizeof(blake3_hash));
   struct mesa_blake3 b;
   _mesa_blake3_init(&b);
   _mesa_blake3_update(&b, info, c->info_size);
   _mesa_blake3_update(&b, layout, c->layout_size);
   _mesa_blake3_update(&b, code->data, code->size);
   _mesa_blake3_final(&b, h.sum);

   char path[600], tmp[640];
   mm_cache_path(c, key, path, sizeof(path));
   /* the process's and this store's: two threads storing one key (pipelines are made on several) write two files */
   static unsigned stores;
   snprintf(tmp, sizeof(tmp), "%s.%d.%u.tmp", path, (int)getpid(), __atomic_add_fetch(&stores, 1, __ATOMIC_RELAXED));
   FILE *f = fopen(tmp, "wb");
   if (!f)
      return;
   bool ok = fwrite(&h, sizeof(h), 1, f) == 1 && fwrite(info, c->info_size, 1, f) == 1 &&
             fwrite(layout, c->layout_size, 1, f) == 1 && fwrite(code->data, code->size, 1, f) == 1;
   ok = fclose(f) == 0 && ok;
   if (ok && rename(tmp, path) == 0)
      c->stores++;
   else
      unlink(tmp);
}

/* MTLPipelineOptionFailOnBinaryArchiveMiss with archives listed (src/pipeline): this thread's creation may use what the
 * shader cache holds and nothing else; a function it would have to compile is a miss (a failure, not a refusal),
 * which the caller answers as Metal does: nil and an error, after which CoreAnimation makes the pipeline again
 * without the option (N7.1's journal: each miss followed by the plain creation). */
static _Thread_local bool mm_cache_only, mm_cache_missed;

void
mm_set_cache_only(bool on)
{
   mm_cache_only = on;
   mm_cache_missed = false;
}

bool
mm_shader_cache_only(void)
{
   return mm_cache_only;
}

bool
mm_cache_only_missed(void)
{
   return mm_cache_missed;
}

bool
mm_shader_cache_only_miss(const char *function)
{
   if (!mm_cache_only)
      return false;
   mm_cache_missed = true;
   mm_set_error(MM_DRIVER ": a binary archive miss: function %s is not in the shader cache", function);
   return true;
}
