/*
 * Copyright © 2026 Darwin on redwood contributors
 * SPDX-License-Identifier: MIT
 *
 * dispatchThreads:threadsPerThreadgroup: of a grid that is not whole threadgroups (Metal's non-uniform threadgroups):
 * the groups at the far end of a direction have fewer threads. No GPU here starts groups of two sizes at once, so the
 * grid is taken apart into at most eight whose groups are all alike: the whole groups, and what is left over along one
 * direction, two of them and all three.
 */
#ifndef MO_PIECES_H
#define MO_PIECES_H

#include "mm_pass.h"

#define MO_PIECES_MOST 8

struct mo_piece {
   uint32_t groups[3], size[3]; /* struct mm_dispatch's */
   struct mm_grid_piece at;
};

/* How many pieces `threads` (none of them 0) in groups of `size` are; the first one's groups are the biggest. Metal's
 * limits are the caller's to look at: threads / size + 1 has to fit 32 bits. */
unsigned mo_pieces(struct mo_piece piece[MO_PIECES_MOST], const uint64_t threads[3], const uint64_t size[3]);

#endif
