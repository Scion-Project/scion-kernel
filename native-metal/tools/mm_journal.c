/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L /* strtok_r, which glibc keeps from -std=c11 */
#include "mm_journal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the journal's R line ------------------------------------------------------------------------------------- */

bool
mm_journal_function(char *seg, struct mm_journal_function *fs)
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
      if (fs->count == MM_JOURNAL_CONSTANTS)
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

static uint64_t
field(const char *line, const char *key)
{
   const char *p = strstr(line, key);
   return p ? strtoull(p + strlen(key), NULL, 10) : 0;
}

bool
mm_journal_render(char *line, struct mm_journal_render *r)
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
   return mm_journal_function(segs[1] + 2, &r->v) && mm_journal_function(segs[2] + 2, &r->f);
}

/* ---- the names of specialized functions (S lines) ------------------------------------------------------------------ */

/* Grown as the journal needs: a fixed table of 256 dropped every alias after the 256th, so each pipeline naming one was
 * refused here ("a render pipeline without a vertex and a fragment function") and never reached the warm cache --
 * Core Animation's Liquid Glass surfaces alone specialize several hundred (Control Centre's ~16 glass pipelines were
 * among the dropped ones: ccfreeze-1217, the first open compiled them on the phone's render thread, ~1 s each). */
struct alias {
   char alias[96], base[96];
};
static struct alias *aliases;
static unsigned nr_aliases, cap_aliases;

void
mm_journal_read_names(const char *text)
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
      if (known)
         continue;
      if (nr_aliases == cap_aliases) {
         const unsigned cap = cap_aliases ? 2 * cap_aliases : 256;
         struct alias *grown = realloc(aliases, cap * sizeof(*aliases));
         if (!grown) {
            fprintf(stderr, "mm_journal: out of memory for %u specialized names\n", cap);
            exit(2);
         }
         aliases = grown;
         cap_aliases = cap;
      }
      snprintf(aliases[nr_aliases].alias, sizeof(aliases[0].alias), "%s", alias);
      snprintf(aliases[nr_aliases].base, sizeof(aliases[0].base), "%s", base);
      nr_aliases++;
   }
}

unsigned
mm_journal_names(void)
{
   return nr_aliases;
}

const char *
mm_journal_name(const char *name)
{
   for (unsigned i = 0; i < nr_aliases; i++)
      if (!strcmp(aliases[i].alias, name))
         return aliases[i].base;
   return name;
}
