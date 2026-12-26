/* SPDX-License-Identifier: MIT */
#include "memory/named.h"
#include "support/refs.h"

/* How many buffers behind the nearest one are asked too: a heap's lie over one another where the program says so, and what
 * is imported twice has two addresses, so more than a few never do */
#define MO_NAMES_OVER 64

/* How many begin at NAME or before it */
static unsigned
mo_names_below(const struct mo_names *n, uint64_t name)
{
   unsigned low = 0, high = n->count;
   while (low < high) {
      const unsigned at = low + (high - low) / 2;
      if (n->all[at].from <= name)
         low = at + 1;
      else
         high = at;
   }
   return low;
}

static bool
mo_names_room(struct mo_names *n)
{
   if (n->count < n->room)
      return true;
   const unsigned room = n->room ? n->room * 2 : 32;
   struct mo_name *all = realloc(n->all, room * sizeof(*all));
   if (!all)
      return false;
   n->all = all;
   n->room = room;
   return true;
}

void
mo_name_add(struct mo_named *d, struct mo_names *n, bool *named, uint64_t from, uint64_t bytes, void *object,
            unsigned *refs)
{
   static bool said;
   if (__atomic_load_n(named, __ATOMIC_ACQUIRE))
      return;
   pthread_mutex_lock(&d->lock);
   if (!*named && mo_names_room(n)) {
      const unsigned at = mo_names_below(n, from);
      memmove(&n->all[at + 1], &n->all[at], (n->count - at) * sizeof(n->all[0]));
      n->all[at] = (struct mo_name){from, bytes, object, refs};
      n->count++;
      __atomic_store_n(named, true, __ATOMIC_RELEASE);
   } else if (!*named && !said) {
      said = true;
      mm_log(MM_DRIVER ": no memory for a resource's name: an argument buffer that has it reads zeros");
   }
   pthread_mutex_unlock(&d->lock);
}

void
mo_name_drop(struct mo_named *d, struct mo_names *n, bool *named, uint64_t from, const void *object)
{
   if (!__atomic_load_n(named, __ATOMIC_ACQUIRE))
      return;
   pthread_mutex_lock(&d->lock);
   for (unsigned at = mo_names_below(n, from); at-- > 0 && n->all[at].from == from;) {
      if (n->all[at].object == object) {
         memmove(&n->all[at], &n->all[at + 1], (n->count - at - 1) * sizeof(n->all[0]));
         n->count--;
         break;
      }
   }
   *named = false;
   pthread_mutex_unlock(&d->lock);
}

void *
mo_name_find(struct mo_named *d, const struct mo_names *n, uint64_t name, uint64_t *at)
{
   void *object = NULL;
   pthread_mutex_lock(&d->lock);
   const unsigned below = mo_names_below(n, name);
   for (unsigned back = 1; !object && back <= below && back <= MO_NAMES_OVER; back++) {
      const struct mo_name *one = &n->all[below - back];
      if (name - one->from < one->bytes && nm_ref_live(one->refs)) {
         *at = name - one->from;
         object = one->object;
      }
   }
   pthread_mutex_unlock(&d->lock);
   return object;
}

void
mo_named_end(struct mo_named *d)
{
   free(d->buffers.all);
   free(d->textures.all);
   free(d->samplers.all);
   pthread_mutex_destroy(&d->lock);
}
