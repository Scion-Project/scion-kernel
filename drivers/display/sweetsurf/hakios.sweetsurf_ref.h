/* SPDX-License-Identifier: MIT-0 */
/*
 * How a process lets an IOSurface go: the IOSurface stand-in's count of a process's clients of one surface. Plain C, no
 * kernel: the xnu fork's iokit/Kernel/arm/SweetSurface.cpp keeps one of these with each surface it mapped into a process,
 * tools/sweetsurf_ref_test.c checks it on a host.
 *
 * Why. iOS 27.2's IOSurfaceClientRelease lets a surface go in two steps: trap 4 under the framework's lock, as its client
 * leaves the framework's table; then, with the lock let go, trap 5 as the client itself goes. Between the two another thread
 * may look the same surface up. The stand-in took one count at each trap: the mapping was gone after trap 4, the lookup in
 * between made a new one, and the old client's trap 5 took that one away from under its owner (backboardd, a memmove in
 * IOSurfaceClientGetBulkAttachments; found by danstronics/ios27-s9plus-exynos, 25 December 2026, on an S9+).
 *
 * So trap 4 only marks a count as going: no lookup finds it any more, its mapping stays. Trap 5 takes a going count first,
 * and one that was not marked only when none is (a client the framework could not make: it sends trap 5 alone).
 *
 * A framework that sent trap 4 alone would leave a mapping behind each time. None is known; should there be one, a process
 * keeps SSR_GOING_MAX going counts and the oldest one goes when another comes.
 */
#ifndef HAKIOS_SWEETSURF_REF_H
#define HAKIOS_SWEETSURF_REF_H

#include <stdint.h>

#define SSR_GOING_MAX   16u

/* one process's clients of one mapping of a surface; its own lock is held for every change */
struct ssr_ref {
	uint32_t count;         /* clients the process has, going ones too */
	uint32_t going;         /* of them, those that sent trap 4 and not yet trap 5 */
};

/* A lookup, a use count or trap 4 finds a mapping some client still has whole. */
static inline int
ssr_live(const struct ssr_ref *r)
{
	return r->count > r->going;
}

/* trap 4, of a live one */
static inline void
ssr_detach(struct ssr_ref *r)
{
	r->going++;
}

/* How well a mapping of the surface suits a trap 5: 2 it has a going count, 1 only live ones, 0 not at all. The best of the
 * process's mappings of that surface is taken, the oldest of equals. */
static inline int
ssr_suits_finish(const struct ssr_ref *r)
{
	return r->going != 0 ? 2 : r->count != 0 ? 1 : 0;
}

/* trap 5. True when that was the last client: the mapping goes. */
static inline int
ssr_finish(struct ssr_ref *r)
{
	if (r->going != 0) {
		r->going--;
	}
	return --r->count == 0;
}

/* One live count taken back at once: a client that never came to be (its id could not be told), and every trap of
 * sweetsurfbook= without SSU_BOOK_RELEASE. True as above. */
static inline int
ssr_drop(struct ssr_ref *r)
{
	return --r->count == 0;
}

#endif /* HAKIOS_SWEETSURF_REF_H */
