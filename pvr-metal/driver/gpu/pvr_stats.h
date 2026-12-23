/* SPDX-License-Identifier: MIT-0 */
/* What memory there is, counted by what it is for. The caller holds the lock its counts are under. */
#ifndef PVR_STATS_H
#define PVR_STATS_H

#include "mm_gpu.h"

/* new memory; its kind (MM_BO_KIND_) is what pvr_stats_gone() wants */
unsigned pvr_stats_new(struct mm_gpu_stats *stats, const char *name, bool imported, uint64_t size);
void pvr_stats_gone(struct mm_gpu_stats *stats, unsigned kind, uint64_t size);

#endif /* PVR_STATS_H */
