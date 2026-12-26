/* SPDX-License-Identifier: MIT */
/*
 * The Metal front end's journal of pipelines (SWEET_MTL2_LOG_PIPELINES=1; NativeBridgeMetalFrontend.mm,
 * journalRenderPipeline and journalComputePipeline), read back by the tools that make those pipelines again on a host:
 * mali-metal/mmtest/pipelines.c and pvr-metal/tests/compare. No GPU's, and no part of a driver.
 */
#ifndef MM_JOURNAL_H
#define MM_JOURNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "NativeMetalObjects.h"

#define MM_JOURNAL_CONSTANTS 64

struct mm_journal_function {
   char name[160]; /* "-": none */
   struct NmbConstant c[MM_JOURNAL_CONSTANTS]; /* they point into what follows: such a struct is not to be copied */
   char cname[MM_JOURNAL_CONSTANTS][96];
   uint8_t bytes[MM_JOURNAL_CONSTANTS][64];
   unsigned count;
};

/* "NAME k1:type:hex k2:type:hex ..." (a constant by index is "#N:type:hex"). The text is edited in place. */
bool mm_journal_function(char *text, struct mm_journal_function *function);

struct mm_journal_render {
   struct NmbRenderPipelineDescriptor d; /* without its functions */
   struct mm_journal_function v, f;
   int journal_ok; /* made on the phone */
   char label[96];
};

/* One R line into a descriptor and its two functions. The line is edited in place. */
bool mm_journal_render(char *line, struct mm_journal_render *r);

/* The journal's S lines: "name=BASE->ALIAS" -- a function the process specialized (newFunctionWithName:
 * constantValues:) under a name of its own (QuartzCore's VfxXh is fixed_vert_lph_spc with its constants; the R lines
 * carry the constants and name the alias). The alias is what an R line says; the library has BASE. */
void mm_journal_read_names(const char *journal);
unsigned mm_journal_names(void);
/* the library's name of a function that a line calls `name` */
const char *mm_journal_name(const char *name);

#endif /* MM_JOURNAL_H */
