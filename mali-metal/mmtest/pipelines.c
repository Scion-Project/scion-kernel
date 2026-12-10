/* SPDX-License-Identifier: MIT */
/*
 * mm-pipelines: a process's render pipelines made again through mali-metal, on the fake GPU, with the shaders of the
 * library they were made from (QuartzCore's default.metallib, read where it lies; nothing of it is kept or printed
 * but function names and counts).
 *
 *   mm-pipelines LIBRARY [pipelines.log]
 *
 * LIBRARY is a .metallib, or "builtin" for mali-metal's built-in functions. pipelines.log is the frontend's pipeline
 * journal (SWEET_MTL2_LOG_PIPELINES=1 in mtl2-env; NativeBridgeMetalFrontend.mm, journalRenderPipeline): one "R" line
 * per render pipeline creation with both functions, their constant values, the colour attachments with their
 * blending, the depth and stencil formats, the sample count, the topology and the vertex descriptor. Every distinct
 * line is made once, through nmb_function_new_specialized and nmb_render_pipeline_new as the frontend calls them,
 * and the result is counted: built, or refused with its reason. Without a journal, every function of the library is
 * made on its own (nmb_function_new): what a pipeline needs first.
 *
 * MM_PIPELINES_LIST=1 lists each function's type (1 vertex, 2 fragment, 3 kernel; 0 refused) and name.
 *
 * MM_PIPELINES_CACHE=DIR gives the device DIR as its shader cache, as the frontend gives a process its cache directory
 * (/var/local/m2v-cache/u<uid> on the phone): the binaries land in DIR/mali-metal/<key>.bin, named by their content
 * alone (the G72's gpu_id, the function's bitcode, its constant values, the targets, the linked layout), so a cache
 * made here from a phone's journal is the one that phone's first launch would have written -- with the same Mesa pin
 * and patches, and the same MM_CACHE_VERSION. The last line says how many were written and found.
 *
 * Exit status: 0 when every pipeline (or function) was made, 1 when some were not, 2 on a usage or input error.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mali_metal.h"
#include "mmd_abi.h"

#define MAX_REASONS 64

static struct {
   char text[160];
   unsigned count;
   char example[96];
} reasons[MAX_REASONS];
static unsigned nr_reasons;

static void
count_reason(const char *why, const char *example)
{
   char text[160];
   /* the reason without the function's name, so one cause is one line (the first 150 characters) */
   why = why && *why ? why : "(no reason)";
   const char *fn = strstr(why, "function ");
   const char *colon = fn ? strstr(fn, ": ") : NULL;
   if (fn && colon && !memchr(fn + 9, ' ', (size_t)(colon - fn - 9)))
      snprintf(text, sizeof(text), "%.*sfunction ...%.130s", (int)(fn - why), why, colon);
   else
      snprintf(text, sizeof(text), "%.150s", why);
   for (unsigned i = 0; i < nr_reasons; i++) {
      if (!strcmp(reasons[i].text, text)) {
         reasons[i].count++;
         return;
      }
   }
   if (nr_reasons == MAX_REASONS) {
      reasons[MAX_REASONS - 1].count++;
      return;
   }
   snprintf(reasons[nr_reasons].text, sizeof(reasons[0].text), "%s", text);
   snprintf(reasons[nr_reasons].example, sizeof(reasons[0].example), "%s", example);
   reasons[nr_reasons++].count = 1;
}

static double
now_ms(void)
{
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   return ts.tv_sec * 1e3 + ts.tv_nsec * 1e-6;
}

static void *
read_file(const char *path, size_t *size)
{
   FILE *f = fopen(path, "rb");
   if (!f)
      return NULL;
   fseek(f, 0, SEEK_END);
   const long n = ftell(f);
   fseek(f, 0, SEEK_SET);
   char *buf = n > 0 ? malloc((size_t)n + 1) : NULL;
   if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
      free(buf);
      buf = NULL;
   }
   fclose(f);
   if (buf) {
      buf[n] = 0;
      *size = (size_t)n;
   }
   return buf;
}

/* ---- the journal's R line ------------------------------------------------------------------------------------- */

#define MAX_CONSTANTS 64

struct fn_spec {
   char name[160];
   struct NmbConstant c[MAX_CONSTANTS];
   char cname[MAX_CONSTANTS][96];
   uint8_t bytes[MAX_CONSTANTS][64];
   unsigned count;
};

/* "NAME k1:type:hex k2:type:hex ..." (a constant by index is "#N:type:hex"); NAME "-": no function */
static bool
parse_function(char *seg, struct fn_spec *fs)
{
   char *save = NULL, *tok = strtok_r(seg, " ", &save);
   if (!tok)
      return false;
   snprintf(fs->name, sizeof(fs->name), "%s", tok);
   fs->count = 0;
   while ((tok = strtok_r(NULL, " ", &save))) {
      char *type = strrchr(tok, ':');
      if (!type || type == tok)
         return false;
      *type = 0;
      char *hex = type + 1;
      type = strrchr(tok, ':');
      if (!type)
         return false;
      *type++ = 0;
      if (fs->count == MAX_CONSTANTS)
         return false;
      const unsigned i = fs->count++;
      struct NmbConstant *c = &fs->c[i];
      memset(c, 0, sizeof(*c));
      c->type = strtoull(type, NULL, 10);
      if (tok[0] == '#') {
         c->index = strtoull(tok + 1, NULL, 10);
      } else {
         snprintf(fs->cname[i], sizeof(fs->cname[i]), "%s", tok);
         c->name = fs->cname[i];
      }
      const size_t n = strlen(hex) / 2;
      if (n > sizeof(fs->bytes[i]))
         return false;
      for (size_t b = 0; b < n; b++) {
         unsigned v;
         if (sscanf(hex + 2 * b, "%2x", &v) != 1)
            return false;
         fs->bytes[i][b] = (uint8_t)v;
      }
      c->bytes = fs->bytes[i];
      c->length = n;
   }
   return true;
}

struct r_line {
   struct NmbRenderPipelineDescriptor d;
   struct fn_spec v, f;
   int journal_ok;
   char label[96];
};

static uint64_t
field(const char *line, const char *key)
{
   const char *p = strstr(line, key);
   return p ? strtoull(p + strlen(key), NULL, 10) : 0;
}

/* One R line into a descriptor and its two functions. The line is edited in place. */
static bool
parse_r(char *line, struct r_line *r)
{
   memset(r, 0, sizeof(*r));
   char *segs[8];
   unsigned n = 0;
   for (char *p = line; n < 8;) {
      segs[n++] = p;
      char *bar = strstr(p, " | ");
      if (!bar)
         break;
      *bar = 0;
      p = bar + 3;
   }
   if (n < 3 || strncmp(segs[1], "v ", 2) || strncmp(segs[2], "f ", 2))
      return false;
   char *head = segs[0];
   r->journal_ok = (int)field(head, " ok=");
   r->d.samples = field(head, " samples=");
   r->d.topology = field(head, " topo=");
   r->d.depth_format = field(head, " ds=");
   const char *slash = strstr(head, " ds=");
   slash = slash ? strchr(slash, '/') : NULL;
   r->d.stencil_format = slash ? strtoull(slash + 1, NULL, 10) : 0;
   r->d.rasterization = 1;
   const char *label = strstr(head, " label=");
   if (label)
      sscanf(label + 7, "%95s", r->label);
   for (char *p = label ? strstr(label, " c") : NULL; p; p = strstr(p + 1, " c")) {
      unsigned i;
      unsigned long long v[9];
      if (sscanf(p, " c%u=%llu:%llu:%llu:%llu:%llu:%llu:%llu:%llu:%llu", &i, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5],
                 &v[6], &v[7], &v[8]) == 10 && i < 8)
         r->d.colors[i] = (struct NmbColorAttachment){v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]};
   }
   for (char *p = label ? strstr(label, " a") : NULL; p; p = strstr(p + 1, " a")) {
      unsigned i;
      unsigned long long v[6];
      if (sscanf(p, " a%u=%llu:%llu:%llu:%llu:%llu:%llu", &i, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 7 && i < 31 &&
          v[2] < 31) {
         r->d.attributes[i] = (struct NmbVertexAttribute){v[0], v[1], v[2]};
         r->d.layouts[v[2]] = (struct NmbVertexLayout){v[3], v[4], v[5]};
         r->d.vertex_inputs = 1;
      }
   }
   return parse_function(segs[1] + 2, &r->v) && parse_function(segs[2] + 2, &r->f);
}

/* The journal's S lines: "name=BASE->ALIAS" -- a function the process specialized (newFunctionWithName:
 * constantValues:) under a name of its own (QuartzCore's VfxXh is fixed_vert_lph_spc with its constants; the R lines
 * carry the constants and name the alias). The alias is what an R line says; the library has BASE. */
#define MAX_ALIASES 256
static struct {
   char alias[96], base[96];
} aliases[MAX_ALIASES];
static unsigned nr_aliases;

static void
read_aliases(const char *text)
{
   for (const char *p = text; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL) {
      if (strncmp(p, "S ", 2))
         continue;
      const char *name = strstr(p, " name=");
      const char *eol = strchr(p, '\n');
      if (!name || (eol && name > eol))
         continue;
      char base[96], alias[96];
      if (sscanf(name + 6, "%95[^- \n]->%95[^ \n]", base, alias) != 2)
         continue;
      bool known = false;
      for (unsigned i = 0; i < nr_aliases && !known; i++)
         known = !strcmp(aliases[i].alias, alias);
      if (known || nr_aliases == MAX_ALIASES)
         continue;
      snprintf(aliases[nr_aliases].alias, sizeof(aliases[0].alias), "%s", alias);
      snprintf(aliases[nr_aliases].base, sizeof(aliases[0].base), "%s", base);
      nr_aliases++;
   }
}

static const char *
base_name(const char *name)
{
   for (unsigned i = 0; i < nr_aliases; i++)
      if (!strcmp(aliases[i].alias, name))
         return aliases[i].base;
   return name;
}

static NmbFunction *
make_function(NmbLibrary *lib, const struct fn_spec *fs)
{
   if (!strcmp(fs->name, "-"))
      return NULL;
   const char *name = base_name(fs->name);
   return fs->count ? mmd_function_new_specialized(lib, name, fs->c, fs->count) : mmd_function_new(lib, name);
}

/* ---- texture shapes (the console's "native-metal: texture" lines) ---------------------------------------------- */

static struct {
   unsigned lines, made, failed, mipmapped, mip_refused;
} tex;

static void
replay_texture(NmbDevice *dev, NmbQueue *q, const char *line)
{
   const char *t = strstr(line, "native-metal: texture ");
   char how[16];
   unsigned long fmt, usage, storage, type, w, h, mips;
   if (!t || sscanf(t, "native-metal: texture %15s fmt %lu", how, &fmt) != 2)
      return;
   const char *u = strstr(t, " usage ");
   if (!u || sscanf(u, " usage %lx storage %lu type %lu %lux%lu mips %lu", &usage, &storage, &type, &w, &h, &mips) != 6)
      return;
   if (strstr(t, "(held as RGBA16Float)"))
      fmt = 115; /* SWEET_MTL2_DEXR's extended-range formats, held as the frontend holds them */
   tex.lines++;
   const struct NmbTextureDescriptor d = {.type = type, .format = fmt, .width = w, .height = h, .depth = 1,
                                          .levels = mips, .samples = 1, .array_length = 1, .usage = usage,
                                          .options = storage << 4};
   /* the frontend's three ways: "device" (the driver's memory), "heap" (a heap's, as Core Animation's automatic heap
    * places it) and "memory" (over a buffer's bytes: an IOSurface or a buffer, one level, the linear row pitch) */
   NmbHeap *heap = NULL;
   NmbBuffer *buffer = NULL;
   NmbTexture *texture = NULL;
   if (!strcmp(how, "heap")) {
      uint64_t sa[2];
      if (mmd_device_heap_texture_size_and_align(dev, &d, sa) && (heap = mmd_heap_new(dev, 0, sa[0], storage << 4)))
         texture = mmd_heap_new_texture(heap, &d, UINT64_MAX);
   } else if (!strcmp(how, "memory")) {
      const uint64_t pitch = mmd_device_linear_bytes_per_row(dev, fmt, w);
      if (pitch && (buffer = mmd_buffer_new(dev, pitch * h, storage << 4, NULL)))
         texture = mmd_texture_new_on_buffer(buffer, &d, 0, pitch, true);
   } else {
      texture = mmd_texture_new(dev, &d);
   }
   char example[96];
   snprintf(example, sizeof(example), "texture %s fmt %lu storage %lu type %lu %lux%lu mips %lu", how, fmt, storage,
            type, w, h, mips);
   if (!texture) {
      tex.failed++;
      count_reason(mmd_last_error(), example);
      mmd_buffer_release(buffer);
      mmd_heap_release(heap);
      return;
   }
   tex.made++;
   if (mips > 1 && storage != 3 /* memoryless: nothing to generate into */) {
      NmbCommandBuffer *cb = mmd_command_buffer_new(q);
      NmbEncoder *e = cb ? mmd_blit_encoder_new(cb) : NULL;
      const bool ok = e && mmd_blit_generate_mipmaps(e, texture);
      if (!ok) {
         tex.mip_refused++;
         count_reason(mmd_last_error(), example);
      }
      if (e)
         mmd_encoder_end(e);
      if (cb && mmd_command_buffer_commit(cb) && mmd_command_buffer_wait(cb, 5000) == 0 && ok)
         tex.mipmapped++;
      mmd_command_buffer_release(cb);
   }
   mmd_texture_release(texture);
   mmd_buffer_release(buffer);
   mmd_heap_release(heap);
}

/* ---- the two modes -------------------------------------------------------------------------------------------- */

static int
replay_journal(NmbDevice *dev, NmbLibrary *lib, char *text)
{
   unsigned lines = 0, unique = 0, built = 0, refused = 0, failed = 0, bad = 0, journal_ok = 0, agree = 0;
   double total = 0, longest = 0;
   char **seen = NULL;
   unsigned nr_seen = 0;
   read_aliases(text);
   NmbQueue *q = mmd_queue_new(dev);
   for (char *save = NULL, *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
      if (strstr(line, "native-metal: texture ") && q)
         replay_texture(dev, q, line);
      if (strncmp(line, "R ", 2))
         continue;
      lines++;
      /* the same pipeline made again (another thread, a later launch): once. The key is the line past its timing. */
      const char *key = strstr(line, " label=");
      key = key ? key : line;
      const char *callers = strrchr(key, '|');
      const size_t keylen = callers ? (size_t)(callers - key) : strlen(key);
      bool dup = false;
      for (unsigned i = 0; i < nr_seen && !dup; i++)
         dup = strlen(seen[i]) == keylen && !strncmp(seen[i], key, keylen);
      if (dup)
         continue;
      seen = realloc(seen, (nr_seen + 1) * sizeof(*seen));
      seen[nr_seen++] = strndup(key, keylen);
      unique++;
      struct r_line *r = calloc(1, sizeof(*r));
      if (!r || !parse_r(line, r)) {
         bad++;
         free(r);
         continue;
      }
      journal_ok += r->journal_ok;
      const double t0 = now_ms();
      NmbFunction *vf = make_function(lib, &r->v);
      NmbFunction *ff = vf || !strcmp(r->v.name, "-") ? make_function(lib, &r->f) : NULL;
      r->d.vertex = vf;
      r->d.fragment = ff;
      NmbRenderPipeline *rp = vf ? mmd_render_pipeline_new(dev, &r->d) : NULL;
      const double ms = now_ms() - t0;
      total += ms;
      longest = ms > longest ? ms : longest;
      char example[96];
      snprintf(example, sizeof(example), "%.44s + %.44s", r->v.name, r->f.name);
      if (rp) {
         built++;
         agree += r->journal_ok == 1;
      } else {
         const char *why = mmd_last_error();
         if (strstr(why, "not supported"))
            refused++;
         else
            failed++;
         agree += r->journal_ok == 0;
         count_reason(why, example);
      }
      mmd_render_pipeline_release(rp);
      mmd_function_release(vf);
      mmd_function_release(ff);
      free(r);
   }
   for (unsigned i = 0; i < nr_seen; i++)
      free(seen[i]);
   free(seen);
   mmd_queue_release(q);
   if (tex.lines)
      printf("mm-pipelines: %u texture shapes: %u made, %u not (failed or refused); mipmaps generated for %u, "
             "refused for %u\n", tex.lines, tex.made, tex.failed, tex.mipmapped, tex.mip_refused);
   printf("mm-pipelines: %u R lines, %u distinct pipelines: %u built, %u refused, %u failed, %u unreadable lines "
          "(%u specialized names from S lines)\n", lines, unique, built, refused, failed, bad, nr_aliases);
   printf("mm-pipelines: the journal's own outcome: %u of %u made on the phone; mali-metal agrees on %u of %u\n",
          journal_ok, unique - bad, agree, unique - bad);
   if (unique > bad)
      printf("mm-pipelines: made in %.0f ms, %.1f ms a pipeline, the longest %.0f ms (this host's build: its "
             "compiler flags and sanitizers, not the phone's)\n", total, total / (unique - bad), longest);
   for (unsigned i = 0; i < nr_reasons; i++)
      printf("mm-pipelines:   %4u x %s  [e.g. %s]\n", reasons[i].count, reasons[i].text, reasons[i].example);
   return lines == 0 && !tex.lines ? 2 : built == unique - bad && !bad && !tex.failed && !tex.mip_refused ? 0 : 1;
}

static int
sweep_functions(NmbLibrary *lib)
{
   const uint32_t n = mmd_library_function_count(lib);
   unsigned made[4] = {0}, refused = 0, failed = 0;
   double total = 0;
   for (uint32_t i = 0; i < n; i++) {
      char name[256];
      mmd_library_function_name(lib, i, name, sizeof(name));
      const double t0 = now_ms();
      NmbFunction *fn = mmd_function_new(lib, name);
      total += now_ms() - t0;
      if (getenv("MM_PIPELINES_LIST"))
         printf("%llu %s\n", fn ? (unsigned long long)mmd_function_type(fn) : 0ull, name);
      if (fn) {
         const uint64_t type = mmd_function_type(fn);
         made[type < 4 ? type : 0]++;
         mmd_function_release(fn);
      } else {
         const char *why = mmd_last_error();
         if (strstr(why, "not supported"))
            refused++;
         else
            failed++;
         count_reason(why, name);
      }
   }
   printf("mm-pipelines: %u functions: %u made (%u vertex, %u fragment, %u kernel), %u refused, %u failed, %.0f ms\n", n,
          made[0] + made[1] + made[2] + made[3], made[1], made[2], made[3], refused, failed, total);
   for (unsigned i = 0; i < nr_reasons; i++)
      printf("mm-pipelines:   %4u x %s  [e.g. %s]\n", reasons[i].count, reasons[i].text, reasons[i].example);
   return refused || failed ? 1 : 0;
}

int
main(int argc, char **argv)
{
   if (argc < 2 || argc > 3) {
      fprintf(stderr, "usage: mm-pipelines LIBRARY.metallib|builtin [pipelines.log]\n");
      return 2;
   }
   const char *cache = getenv("MM_PIPELINES_CACHE");
   NmbDevice *dev = mmd_device_open("fake", cache && *cache ? cache : NULL);
   if (!dev) {
      fprintf(stderr, "mm-pipelines: no device: %s\n", mmd_last_error());
      return 2;
   }
   size_t size = 0;
   void *bytes = NULL;
   NmbLibrary *lib;
   if (!strcmp(argv[1], "builtin")) {
      lib = mmd_library_new(dev, MM_BUILTIN_LIBRARY, strlen(MM_BUILTIN_LIBRARY), false);
   } else {
      if (!(bytes = read_file(argv[1], &size))) {
         fprintf(stderr, "mm-pipelines: cannot read %s\n", argv[1]);
         return 2;
      }
      lib = mmd_library_new(dev, bytes, size, false);
   }
   if (!lib) {
      fprintf(stderr, "mm-pipelines: the library: %s\n", mmd_last_error());
      return 2;
   }
   int rc;
   if (argc == 3) {
      size_t n;
      char *text = read_file(argv[2], &n);
      if (!text) {
         fprintf(stderr, "mm-pipelines: cannot read %s\n", argv[2]);
         return 2;
      }
      rc = replay_journal(dev, lib, text);
      free(text);
   } else {
      rc = sweep_functions(lib);
   }
   if (cache && *cache) {
      struct NmbShaderCacheStats c;
      if (mmd_device_shader_cache_stats(dev, &c))
         printf("mm-pipelines: shader cache %s/mali-metal: %llu compiled, %llu written, %llu found\n", cache,
                (unsigned long long)c.misses, (unsigned long long)c.writes, (unsigned long long)c.hits);
   }
   mmd_library_release(lib);
   free(bytes);
   mmd_device_release(dev);
   return rc;
}
