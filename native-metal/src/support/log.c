/* SPDX-License-Identifier: MIT */
/* What the driver says: a thread's last error, refusals and lines to the frontend's hooks, MM_VERBOSE's lines. */
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "mm_log.h"

static _Thread_local char mm_error[256];

const char *
mm_last_error(void)
{
   return mm_error;
}

static _Thread_local const char *mm_call;
static void (*mm_refusal)(const char *call, const char *reason);

void
mm_set_refusal_hook(void (*hook)(const char *call, const char *reason))
{
   mm_refusal = hook;
}

static void (*mm_log_hook)(const char *line);

void
mm_set_log_hook(void (*hook)(const char *line))
{
   mm_log_hook = hook;
}

static FILE *mm_vfile;       /* MM_LOG_FILE (mm_log_open) */
static uint64_t mm_vfile_max; /* the most of it, bytes */

void
mm_log(const char *fmt, ...)
{
   char line[512];
   va_list ap;
   va_start(ap, fmt);
   vsnprintf(line, sizeof(line), fmt, ap);
   va_end(ap);
   void (*hook)(const char *) = mm_log_hook;
   if (hook)
      hook(line);
   if (mm_vfile) /* MM_LOG_FILE: a copy, whether or not a hook took it */
      fprintf(mm_vfile, "%s\n", line);
   else if (!hook)
      fprintf(stderr, "%s\n", line);
}

void
mm_set_call(const char *call)
{
   mm_call = call;
}

void
mm_refuse_now(const char *call, const char *reason)
{
   void (*hook)(const char *, const char *) = mm_refusal;
   if (hook)
      hook(call, reason);
}

void
mm_set_error(const char *fmt, ...)
{
   va_list ap;
   va_start(ap, fmt);
   vsnprintf(mm_error, sizeof(mm_error), fmt, ap);
   va_end(ap);
   /* A refusal (something this driver does not do, as opposed to a failure such as running out of memory): the
    * frontend's hook logs it once and keeps the process on metal2vulkan from its next launch (NATIVE-METAL.md, §7). */
   static const char refused[] = MM_DRIVER ": not supported";
   if (mm_refusal && !strncmp(mm_error, refused, sizeof(refused) - 1))
      mm_refusal(mm_call, mm_error);
   mm_call = NULL;
}

int mm_verbose;

FILE *
mm_verbose_out(void)
{
   return mm_vfile ? mm_vfile : stderr;
}

/* After a pass's verbose lines: past the cap the file stops growing and MM_VERBOSE turns off. */
void
mm_verbose_check(void)
{
   if (mm_vfile && mm_verbose && ftell(mm_vfile) > (long)mm_vfile_max) {
      mm_verbose = 0;
      mm_log(MM_DRIVER ": switch: MM_LOG_FILE reached MM_LOG_MAX_MB (%u MiB): verbose lines stop",
             (unsigned)(mm_vfile_max >> 20));
   }
}

unsigned
mm_env_uint(const char *name, unsigned dflt, unsigned max)
{
   const char *v = getenv(name);
   if (!v || !*v)
      return dflt;
   char *end;
   const unsigned long n = strtoul(v, &end, 10);
   return *end || n > max ? dflt : (unsigned)n;
}

void
mm_log_open(void)
{
   if (mm_vfile)
      fclose(mm_vfile);
   mm_vfile = NULL;
   if (getenv("MM_VERBOSE") && getenv("MM_VERBOSE")[0] == '1')
      mm_verbose = 1;
   mm_vfile_max = (uint64_t)mm_env_uint("MM_LOG_MAX_MB", 16, 4096) << 20;
   const char *file = getenv("MM_LOG_FILE");
   if (file && *file) { /* MM_VERBOSE's lines, if it is on, and the report of a hung job (mm_log) */
      mm_vfile = fopen(file, "a");
      if (mm_vfile)
         setvbuf(mm_vfile, NULL, _IOLBF, 0);
      mm_log(MM_DRIVER ": switch: " MM_DRIVER "'s lines (the hang report, MM_VERBOSE's) also to %s%s%s", file, mm_vfile ? "" : ": cannot open it: ",
             mm_vfile ? "" : strerror(errno));
   }
}
