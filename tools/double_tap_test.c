/* SPDX-License-Identifier: MIT-0 */
/*
 * Double tap to wake on the host: hakios.double_tap.h, by hand-written cases at and just past each limit, and by random
 * events against what must hold whatever the fingers do. usage: tools/double-tap-test.sh
 */
#include <stdio.h>
#include <stdlib.h>

#include "../drivers/input/touch/hakios.double_tap.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "double-tap: line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

/* two taps with finger 0; the verdict of the second one's lift */
static enum dtap_verdict
twice(unsigned held1, unsigned pause, unsigned held2, int moved, int apart, bool off, bool wanted)
{
	struct dtap t = { 0 };
	uint64_t ms = 5000;
	enum dtap_verdict v, taken = off && wanted ? DTAP_TAKEN : DTAP_PASS;

	CHECK(dtap_event(&t, 0, true, 700, 1500, ms, off, wanted) == taken);
	ms += held1;
	CHECK(dtap_event(&t, 0, false, 700, 1500, ms, off, wanted) == taken);
	ms += pause;
	CHECK(dtap_event(&t, 0, true, 700, 1500 + apart, ms, off, wanted) == taken);
	CHECK(dtap_event(&t, 0, true, 700 - moved, 1500 + apart, ms, off, wanted) == taken);
	CHECK(dtap_event(&t, 0, true, 700, 1500 + apart, ms, off, wanted) == taken);
	ms += held2;
	v = dtap_event(&t, 0, false, 700, 1500 + apart, ms, off, wanted);
	CHECK(t.down == 0 && t.dark == 0);
	return v;
}

static void
limits(void)
{
	CHECK(twice(60, 100, 60, 0, 0, true, true) == DTAP_WAKE);
	CHECK(twice(0, 0, 0, 0, 0, true, true) == DTAP_WAKE);   /* both out of the chip's queue in one poll */
	CHECK(twice(300, 450, 300, 59, 249, true, true) == DTAP_WAKE);
	CHECK(twice(300, 450, 300, -59, -249, true, true) == DTAP_WAKE);
	CHECK(twice(301, 100, 60, 0, 0, true, true) == DTAP_TAKEN);
	CHECK(twice(60, 451, 60, 0, 0, true, true) == DTAP_TAKEN);
	CHECK(twice(60, 100, 301, 0, 0, true, true) == DTAP_TAKEN);
	CHECK(twice(60, 100, 60, 60, 0, true, true) == DTAP_TAKEN);
	CHECK(twice(60, 100, 60, -60, 0, true, true) == DTAP_TAKEN);
	CHECK(twice(60, 100, 60, 0, 250, true, true) == DTAP_TAKEN);
	CHECK(twice(60, 100, 60, 0, -250, true, true) == DTAP_TAKEN);
	CHECK(twice(60, 100, 60, 0, 0, false, true) == DTAP_PASS);
	CHECK(twice(60, 100, 60, 0, 0, true, false) == DTAP_PASS);     /* dt2w=0: all as before */
}

static void
stories(void)
{
	struct dtap t = { 0 };

	/* a single tap wakes nothing; a third does not count the second twice */
	CHECK(dtap_event(&t, 1, true, 10, 10, 100, true, true) == DTAP_TAKEN);
	CHECK(dtap_event(&t, 1, false, 10, 10, 150, true, true) == DTAP_TAKEN);
	CHECK(dtap_event(&t, 1, true, 10, 10, 200, true, true) == DTAP_TAKEN);
	CHECK(dtap_event(&t, 1, false, 10, 10, 250, true, true) == DTAP_WAKE);
	CHECK(dtap_event(&t, 1, true, 10, 10, 300, true, true) == DTAP_TAKEN);
	CHECK(dtap_event(&t, 1, false, 10, 10, 350, true, true) == DTAP_TAKEN);

	/* a finger down before the screen went off is iOS's to the end, and a tap beside it is none */
	t = (struct dtap){ 0 };
	CHECK(dtap_event(&t, 0, true, 5, 5, 100, false, true) == DTAP_PASS);
	for (unsigned k = 0; k < 2; k++) {
		CHECK(dtap_event(&t, 1, true, 10, 10, 200 + 100 * k, true, true) == DTAP_TAKEN);
		CHECK(dtap_event(&t, 1, false, 10, 10, 250 + 100 * k, true, true) == DTAP_TAKEN);
	}
	CHECK(dtap_event(&t, 0, true, 6, 6, 500, true, true) == DTAP_PASS);
	CHECK(dtap_event(&t, 0, false, 6, 6, 510, true, true) == DTAP_PASS);

	/* the screen comes on under a dark finger: iOS does not hear of it before it is lifted and put down again */
	t = (struct dtap){ 0 };
	CHECK(dtap_event(&t, 2, true, 10, 10, 100, true, true) == DTAP_TAKEN);
	CHECK(dtap_event(&t, 2, true, 10, 10, 110, false, true) == DTAP_TAKEN);
	CHECK(dtap_event(&t, 2, true, 10, 10, 120, false, false) == DTAP_TAKEN);
	CHECK(dtap_event(&t, 2, false, 10, 10, 130, false, true) == DTAP_TAKEN);
	CHECK(dtap_event(&t, 2, true, 10, 10, 140, false, true) == DTAP_PASS);
	CHECK(dtap_event(&t, 2, false, 10, 10, 150, false, true) == DTAP_PASS);

	/* the screen came on by itself during the second tap: Home is not pressed */
	t = (struct dtap){ 0 };
	(void)dtap_event(&t, 0, true, 10, 10, 100, true, true);
	(void)dtap_event(&t, 0, false, 10, 10, 150, true, true);
	(void)dtap_event(&t, 0, true, 10, 10, 200, true, true);
	CHECK(dtap_event(&t, 0, false, 10, 10, 250, false, true) == DTAP_TAKEN);

	/* the chip lost count: a dark finger is dropped in silence, iOS's is reported, and the first tap is forgotten */
	t = (struct dtap){ 0 };
	(void)dtap_event(&t, 0, true, 10, 10, 90, false, true);
	(void)dtap_event(&t, 1, true, 10, 10, 100, true, true);
	CHECK(dtap_lost(&t, 0) && !dtap_lost(&t, 1) && dtap_lost(&t, DTAP_FINGERS));
	CHECK(t.down == 0 && t.dark == 0);
	(void)dtap_event(&t, 1, true, 10, 10, 110, true, true);
	(void)dtap_event(&t, 1, false, 10, 10, 120, true, true);
	CHECK(t.one && dtap_lost(&t, 3) && !t.one);
	CHECK(dtap_event(&t, DTAP_FINGERS, true, 10, 10, 130, true, true) == DTAP_PASS && t.down == 0);
}

/* random fingers: iOS gets whole strokes only, and a wake has two lifts of lone dark fingers within the limits' sum */
static unsigned
random_fingers(void)
{
	struct dtap t = { 0 };
	bool down[DTAP_FINGERS] = { false }, told[DTAP_FINGERS] = { false };
	bool off = false;
	uint64_t ms = 1, lift[2] = { 0, 0 };
	unsigned wakes = 0, on_glass = 0;

	srand(27);
	for (unsigned n = 0; n < 2000000; n++) {
		unsigned id = rand() % 8 ? 0 : 1u + (unsigned)rand() % (DTAP_FINGERS - 1u);
		bool to = rand() % 4 == 0 ? down[id] : !down[id];
		if (id == 0 && on_glass > down[0]) {
			for (id = 1; id < DTAP_FINGERS - 1u && !down[id]; id++) {       /* (the others do not stay long) */
			}
		}
		to = id == 0 ? to : !down[id];
		int x = 700 + rand() % 65, y = 1500 + rand() % 65;
		enum dtap_verdict v;

		ms += (unsigned)rand() % 200;
		if (rand() % 40 == 0) {
			off = !off;
		}
		if (!down[id] && !to) {
			continue;
		}
		v = dtap_event(&t, id, to, x, y, ms, off, true);
		CHECK((v == DTAP_PASS) == (down[id] ? told[id] : !off));
		CHECK(v != DTAP_WAKE || (off && !to && on_glass == 1 && lift[0] != 0 &&
		    ms - lift[0] <= DTAP_PAUSE_MS + DTAP_TAP_MS));
		wakes += v == DTAP_WAKE;
		told[id] = to && v == DTAP_PASS;
		on_glass += (unsigned)to - (unsigned)down[id];
		if (down[id] && !to) {
			lift[0] = v == DTAP_TAKEN ? ms : 0;
		}
		down[id] = to;
		for (unsigned f = 0; f < DTAP_FINGERS; f++) {
			CHECK(((t.down >> f) & 1u) == down[f] && ((t.dark >> f) & 1u) == (down[f] && !told[f]));
		}
	}
	CHECK(wakes > 1000);
	return wakes;
}

int
main(void)
{
	limits();
	stories();
	printf("double-tap: OK (%u wakes in 2000000 random events)\n", random_fingers());
	return 0;
}
