/* SPDX-License-Identifier: MIT */
/* Which resources a program has the names of: what it may have written into an argument buffer. A buffer's is its GPU
 * address, a texture's or a sampler's the address of its object. */
#ifndef NM_NAMED_H
#define NM_NAMED_H

#include "objects.h"

struct mo_name {
   uint64_t from, bytes; /* a buffer answers to every address inside it, the others (1) to one number */
   void *object;
   unsigned *refs; /* the object's (support/refs.h) */
};

/* Ordered by `from`. Zeros: nothing named */
struct mo_names {
   struct mo_name *all;
   unsigned count, room;
};

/* The device's three, and what guards them */
struct mo_named {
   pthread_mutex_t lock;
   struct mo_names buffers, textures, samplers;
};

/* The first time something's name is asked for, and when it goes. *named is the object's own note of being there (the
 * second call does nothing without it). No memory for it: it is said once, and the name leads nowhere */
void mo_name_add(struct mo_named *, struct mo_names *, bool *named, uint64_t from, uint64_t bytes, void *object,
                 unsigned *refs);
void mo_name_drop(struct mo_named *, struct mo_names *, bool *named, uint64_t from, const void *object);
/* NULL: nobody's. *at: how far into it NAME is. The caller has a reference of its own then: another thread may release the
 * object the moment it is found */
void *mo_name_find(struct mo_named *, const struct mo_names *, uint64_t name, uint64_t *at);
void mo_named_end(struct mo_named *);

#endif /* NM_NAMED_H */
