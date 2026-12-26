/* SPDX-License-Identifier: MIT */
/* What a command buffer holds itself, until its work is over. What a program binds is held by the frontend, which sees it;
 * what a shader takes out of an argument buffer nobody but the driver has looked up. */
#ifndef NM_HOLDS_H
#define NM_HOLDS_H

#include <stdbool.h>

struct mo_hold {
   void *object;
   void (*let_go)(void *object);
};

/* Zeros: nothing held. One thread at a time: who encodes, then the queue's */
struct mo_holds {
   struct mo_hold *all;
   unsigned count, room;
};

/* Takes the caller's reference over. One that is held already goes back at once: one of each is enough. False: no memory
 * for it, and the reference is gone too */
bool mo_hold(struct mo_holds *, void *object, void (*let_go)(void *object));
void mo_holds_end(struct mo_holds *);

#endif /* NM_HOLDS_H */
