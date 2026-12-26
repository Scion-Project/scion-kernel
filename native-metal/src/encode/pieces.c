/*
 * Copyright © 2026 Darwin on redwood contributors
 * SPDX-License-Identifier: MIT
 */
#include "pieces.h"

unsigned
mo_pieces(struct mo_piece piece[MO_PIECES_MOST], const uint64_t threads[3], const uint64_t size[3])
{
   unsigned n = 0;
   for (unsigned over = 0; over < 8; over++) { /* bit i: the group at the far end of direction i, which is not whole */
      struct mo_piece p = {.at.follows = n != 0};
      bool some = true;
      for (unsigned i = 0; i < 3; i++) {
         const uint64_t whole = threads[i] / size[i], rest = threads[i] % size[i];
         const bool end = over >> i & 1;
         p.groups[i] = end ? 1 : (uint32_t)whole;
         p.size[i] = (uint32_t)(end ? rest : size[i]);
         p.at.first_group[i] = end ? (uint32_t)whole : 0;
         p.at.first_thread[i] = end ? (uint32_t)(whole * size[i]) : 0;
         p.at.all_groups[i] = (uint32_t)(whole + (rest != 0));
         p.at.all_threads[i] = (uint32_t)threads[i];
         some &= p.groups[i] != 0 && p.size[i] != 0;
      }
      if (some)
         piece[n++] = p;
   }
   return n;
}
