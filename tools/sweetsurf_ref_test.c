/* SPDX-License-Identifier: MIT-0 */
/*
 * Host test of drivers/display/sweetsurf/hakios.sweetsurf_ref.h, how a process lets an IOSurface go. A model of what iOS 27.2's
 * IOSurface.framework does, with the kernel's side made of the header's functions the way SweetSurface.cpp does it: a table
 * of clients by surface under a lock; a use finds the client there or looks the surface up and makes one; a release drops a
 * reference and the last one sends trap 4 inside the lock and trap 5 outside it. Three threads that each take the same
 * surface and let it go, twice, in every order their steps can come in; at every step each client that some thread still
 * holds must have its mapping, and at the end nothing may be left.
 */
#include <stdio.h>
#include <string.h>

#include "../drivers/display/sweetsurf/hakios.sweetsurf_ref.h"

static int failures;
static unsigned long states;

#define CHECK(c, what) do { if (!(c)) { if (failures++ < 10) printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, what); } } while (0)

#define THREADS 3
#define ROUNDS  2
#define MAPS    8

enum { TAKE, LEAVE, TRAP5, STEPS };

struct world {
	struct ssr_ref map[MAPS];       /* the kernel's: the process's mappings of the surface, oldest first */
	unsigned id[MAPS], maps, next;  /* a mapping's name, for the framework's side to know it by */
	unsigned table_map;             /* the framework's: its client's mapping (0 no client in the table) ... */
	unsigned table_refs;            /* ... and how many threads hold it */
	unsigned held[THREADS];         /* the mapping each thread uses */
	int step[THREADS], round[THREADS];
};

static void
map_remove(struct world *w, unsigned i)
{
	w->maps--;
	memmove(&w->map[i], &w->map[i + 1], (w->maps - i) * sizeof(w->map[0]));
	memmove(&w->id[i], &w->id[i + 1], (w->maps - i) * sizeof(w->id[0]));
}

static unsigned
kernel_lookup(struct world *w)
{
	for (unsigned i = 0; i < w->maps; i++) {
		if (ssr_live(&w->map[i])) {
			w->map[i].count++;      /* two threads' first lookups at once: SweetSurface.cpp counts there */
			return w->id[i];
		}
	}
	w->map[w->maps] = (struct ssr_ref){ 1, 0 };
	w->id[w->maps++] = ++w->next;
	return w->next;
}

static void
kernel_trap4(struct world *w)
{
	for (unsigned i = 0; i < w->maps; i++) {
		if (ssr_live(&w->map[i])) {
			ssr_detach(&w->map[i]);
			return;
		}
	}
	CHECK(0, "trap 4 finds the client's mapping");
}

static void
kernel_trap5(struct world *w)
{
	unsigned best = MAPS;
	int suits = 0;
	for (unsigned i = 0; i < w->maps; i++) {
		if (ssr_suits_finish(&w->map[i]) > suits) {
			suits = ssr_suits_finish(&w->map[i]);
			best = i;
		}
	}
	CHECK(best != MAPS, "trap 5 finds the client's mapping");
	if (best != MAPS && ssr_finish(&w->map[best])) {
		map_remove(w, best);
	}
}

static void
look(const struct world *w)
{
	for (unsigned t = 0; t < THREADS; t++) {
		unsigned found = w->held[t] == 0;
		for (unsigned i = 0; i < w->maps; i++) {
			found |= w->id[i] == w->held[t];
			CHECK(w->map[i].count != 0 && w->map[i].count >= w->map[i].going, "the counts of a mapping hold together");
		}
		CHECK(found, "a client in use has its mapping");
	}
}

/* thread t's next step; the locked parts are one step each, as the framework's lock makes them */
static void
step(struct world *w, unsigned t)
{
	switch (w->step[t]) {
	case TAKE:
		if (w->table_map == 0) {
			w->table_map = kernel_lookup(w);
		}
		w->table_refs++;
		w->held[t] = w->table_map;
		w->step[t] = LEAVE;
		break;
	case LEAVE:
		w->held[t] = 0;
		w->step[t] = TAKE;
		if (--w->table_refs == 0) {
			w->table_map = 0;
			kernel_trap4(w);
			w->step[t] = TRAP5;
		} else {
			w->round[t]++;
		}
		break;
	case TRAP5:
		kernel_trap5(w);
		w->step[t] = TAKE;
		w->round[t]++;
		break;
	}
}

static void
every_order(const struct world *w)
{
	int moved = 0;
	states++;
	look(w);
	for (unsigned t = 0; t < THREADS && failures < 10; t++) {
		if (w->round[t] < ROUNDS) {
			struct world next = *w;
			step(&next, t);
			every_order(&next);
			moved = 1;
		}
	}
	if (!moved) {
		CHECK(w->maps == 0, "nothing is left when every client is gone");
	}
}

int
main(void)
{
	struct world w;
	struct ssr_ref r = { 1, 0 };

	memset(&w, 0, sizeof(w));
	every_order(&w);

	CHECK(ssr_live(&r) && ssr_suits_finish(&r) == 1, "a new client's");
	ssr_detach(&r);
	CHECK(!ssr_live(&r) && ssr_suits_finish(&r) == 2 && r.count == 1, "going: not found, still mapped");
	CHECK(ssr_finish(&r) && r.count == 0 && r.going == 0 && ssr_suits_finish(&r) == 0, "gone");

	r = (struct ssr_ref){ 1, 0 };
	CHECK(ssr_finish(&r), "trap 5 alone: a client the framework could not make");

	r = (struct ssr_ref){ 2, 0 };           /* two threads mapped it at once: two clients, one mapping */
	ssr_detach(&r);
	CHECK(ssr_live(&r) && !ssr_finish(&r) && ssr_live(&r) && r.count == 1 && r.going == 0, "one of two goes, the other stays");
	r = (struct ssr_ref){ 2, 1 };
	CHECK(!ssr_drop(&r) && r.count == 1 && r.going == 1 && !ssr_live(&r), "a client that never came to be is not the going one");

	if (failures) {
		printf("sweetsurf_ref_test: %d FAILED\n", failures);
		return 1;
	}
	printf("sweetsurf_ref_test: OK (%lu states)\n", states);
	return 0;
}
