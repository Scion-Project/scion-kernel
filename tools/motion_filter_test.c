/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/motion_filter_test.c: userland/src/motion_filter.h (Compass's attitude and heading on a phone without Apple's motion
 * coprocessor) on a computer, with made-up sensors: a phone whose true attitude is known, and what its three sensors would
 * say. Run by tools/motion-filter-test.sh under the address and undefined-behaviour sanitizers.
 */
#include <stdio.h>
#include "motion_filter.h"

#define STEP    0.01
#define FLAT    0.0
#define HELD    45.0
#define UP      90.0

static unsigned long checks, failures;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL line %d: %s: ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

static double t;                /* the gyroscope's clock */
static quat truth;
static double rad(double degrees) { return degrees * M_PI / 180; }
static double heading(void) { return heading_told(now.north, now.q); }

static double
off(double a, double b)
{
	double d = fabs(fmod(a - b, 360));

	return d > 180 ? 360 - d : d;
}

/* the top (or, upright, the back) to `h` degrees clockwise from the north, tipped up by `pitch` from lying flat */
static quat
posed(double h, double pitch)
{
	quat tip = { sin(rad(pitch) / 2), 0, 0, cos(rad(pitch) / 2) };

	return about_up(tip, rad(-90 - h));     /* (at 0 the top points to the west's opposite: -90 brings it to x) */
}

static void acc(void) { on_acc(turned_back(truth, (vec){ 0, 0, -1 })); }
/* the earth's field in the middle of Europe: 20 uT to the north, 45 down; `wrong` degrees off */
static void field(double wrong) { on_field(turned_back(truth, (vec){ 20 * cos(rad(wrong)), 20 * sin(rad(wrong)), -45 })); }

/* for `s` seconds: turned clockwise by `speed` degrees a second about the up, the field `wrong` degrees off, or none */
static void
run(double s, double speed, double wrong, bool magnetometer)
{
	for (int i = 0, n = (int)(s / STEP + 0.5); i < n; i++) {
		truth = about_up(truth, rad(-speed * STEP));
		t += STEP;
		acc();
		if (magnetometer) {
			field(wrong);
		}
		on_rate(turned_back(truth, (vec){ 0, 0, rad(-speed) }), t);
	}
}

static void
fresh(double h, double pitch)
{
	now = (typeof(now)){ .q = { 0, 0, 0, 1 } };
	truth = posed(h, pitch);
	t = 5000;                       /* the phone has been on for a while */
}

int
main(void)
{
	static const double pitches[] = { FLAT, HELD, UP };
	double h;

	/* every direction, lying, held and upright; and a steady spin */
	for (unsigned p = 0; p < 3; p++) {
		for (h = 0; h < 360; h += 15) {
			fresh(h, pitches[p]);
			run(0.5, 0, 0, true);
			CHECK(off(heading(), h) < 0.5, "pitch %.0f: %.1f for %.1f", pitches[p], heading(), h);
		}
		fresh(0, pitches[p]);
		run(0.5, 0, 0, true);
		run(5, 120, 0, true);
		CHECK(off(heading(), 600) < 2, "pitch %.0f, spinning: %.1f for 240", pitches[p], heading());
	}

	/* whichever speaks first, a field 60 degrees off for the first 0.3 s is soon forgotten */
	for (int first = 0; first < 2; first++) {
		fresh(90, FLAT);
		acc();
		if (first == 0) {
			field(60);
			field(60);
		} else {
			on_rate((vec){ 0, 0, 0 }, t);
		}
		run(0.3, 0, 60, true);
		CHECK(off(heading(), 90) > 30, "the wrong field was not taken: %.1f", heading());
		run(0.5, 0, 0, true);
		CHECK(off(heading(), 90) < 5, "first %d, after 0.5 s: %.1f for 90", first, heading());
		run(1, 0, 0, true);
		CHECK(off(heading(), 90) < 0.5, "first %d, after 1.5 s: %.1f for 90", first, heading());
	}

	/* no magnetometer: no heading, and never one that reads as a direction */
	fresh(90, FLAT);
	CHECK(heading() < 0, "nothing yet: %.1f", heading());
	run(3, 0, 0, false);
	CHECK(now.made && heading() < 0, "no field: %.1f", heading());
	/* nor one from a field that has no north in it */
	on_field((vec){ 0, 0, -45 });
	run(0.1, 0, 0, false);
	CHECK(heading() < 0, "only a field straight down: %.1f", heading());

	/* suspended, and turned by 170 degrees and tipped up meanwhile: right again at once */
	fresh(10, FLAT);
	run(3, 0, 0, true);
	truth = posed(180, HELD);
	t += 20;
	run(0.1, 0, 0, true);
	CHECK(off(heading(), 180) < 1, "after a gap: %.1f for 180", heading());
	CHECK(turned(now.q, (vec){ 0, 1, 0 }).z > 0.69, "after a gap: not tipped up");
	/* the same when the magnetometer's first value after it is wrong */
	truth = posed(90, FLAT);
	t += 20;
	run(0.1, 0, 60, true);
	run(1, 0, 0, true);
	CHECK(off(heading(), 90) < 0.5, "after a gap, a wrong field first: %.1f for 90", heading());

	/* the magnetometer stops, and the phone is turned by 90 degrees: the old field does not turn the dial back */
	fresh(0, FLAT);
	run(3, 0, 0, true);
	run(1, 90, 0, false);
	run(5, 0, 0, false);
	CHECK(off(heading(), 90) < 25, "a field that is old: %.1f for 90", heading());
	h = heading();
	run(5, 0, 0, false);
	CHECK(off(heading(), h) < 0.01, "a field that is old still pulls: %.2f, then %.2f", h, heading());
	run(8, 0, 0, true);
	CHECK(off(heading(), 90) < 0.5, "the magnetometer is back: %.1f for 90", heading());

	printf("motion_filter_test: %lu checks, %lu failures\n", checks, failures);
	return failures != 0;
}
