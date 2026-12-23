/* SPDX-License-Identifier: MIT */
#ifndef NM_USES_H
#define NM_USES_H

#include "mm_gpu.h"

/* What a pass reads and writes (mm_pass_uses). free() its ranges. */
struct mm_uses {
   struct mm_range *ranges; /* grown */
   unsigned nr, cap;
   bool all;   /* out of memory for them: every imported buffer is synced */
   bool dirty; /* added in O(1), neither sorted nor merged: mm_uses_merge does it */
};

/* A range the pass reads or writes, once: a range that overlaps or touches one already listed widens it (their union
 * is contiguous, so it covers nothing the pass does not use), a written one marks it written. The list grows: before
 * N10.2 a pass of more than 128 ranges synced every imported buffer of the process instead, whatever its owner had
 * done with it (N10.1's SIGSEGV: one its owner had unmapped). Out of memory, *all as before (each walk is clamped to
 * the mapping, mm_cache_clean_invalidate_mapped). */
void mm_uses_add(struct mm_uses *, uint64_t gpu, uint64_t size, bool written, unsigned kind, unsigned slot);
void mm_uses_merge(struct mm_uses *);

#endif /* NM_USES_H */
