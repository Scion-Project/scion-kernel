/* SPDX-License-Identifier: MIT */
#include "queue/holds.h"

#include <stdlib.h>

#include "mm_log.h"

/* How far back a look for the same object goes: draws one after the other take the same things out of a set. One that is
 * held twice does no harm */
#define MO_HOLDS_BACK 32

bool
mo_hold(struct mo_holds *h, void *object, void (*let_go)(void *object))
{
   for (unsigned back = 1; back <= h->count && back <= MO_HOLDS_BACK; back++) {
      if (h->all[h->count - back].object == object) {
         let_go(object);
         return true;
      }
   }
   if (h->count == h->room) {
      const unsigned room = h->room ? h->room * 2 : 16;
      struct mo_hold *all = realloc(h->all, room * sizeof(*all));
      if (!all) {
         let_go(object);
         mm_set_error(MM_DRIVER ": out of memory");
         return false;
      }
      h->all = all;
      h->room = room;
   }
   h->all[h->count++] = (struct mo_hold){object, let_go};
   return true;
}

void
mo_holds_end(struct mo_holds *h)
{
   for (unsigned i = 0; i < h->count; i++)
      h->all[i].let_go(h->all[i].object);
   free(h->all);
   *h = (struct mo_holds){0};
}
