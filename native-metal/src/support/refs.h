/* SPDX-License-Identifier: MIT */
#ifndef NM_REFS_H
#define NM_REFS_H

#include <stdbool.h>

/* An object's reference count, changed by any thread: a texture is viewed and noted by the thread that encodes while the
 * queue's completion thread, or another thread of the program, lets go of the same texture. With `refs++` and `--refs` two
 * changes at once can lose one, and the texture is freed under whoever still draws with it (backboardd on an S9+,
 * 24 December 2026: danstronics/ios27-s9plus-exynos, whose fix this is).
 *
 * Whoever calls nm_ref() holds a reference already, so it needs no order; the last nm_unref() sees what every other holder
 * did to the object. */
static inline void
nm_ref(unsigned *refs)
{
   (void)__atomic_add_fetch(refs, 1, __ATOMIC_RELAXED);
}

/* True when that was the last one: the caller frees the object. */
static inline bool
nm_unref(unsigned *refs)
{
   return __atomic_sub_fetch(refs, 1, __ATOMIC_ACQ_REL) == 0;
}

static inline unsigned
nm_refs(const unsigned *refs)
{
   return __atomic_load_n(refs, __ATOMIC_ACQUIRE);
}

#endif /* NM_REFS_H */
