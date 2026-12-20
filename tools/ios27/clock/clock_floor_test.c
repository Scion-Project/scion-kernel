/* SPDX-License-Identifier: MIT-0 */
/* clock_floor_test.c -- the rules of clock_floor.h, on the host (clock-floor-test.sh builds and runs it). */
#include <stdio.h>
#include "clock_floor.h"

static int failed;

static void
is(const char *what, long long got, long long want)
{
	if (got != want) {
		failed++;
		printf("FAIL %s: got %lld, want %lld\n", what, got, want);
	}
}

int
main(void)
{
	const long long build = 1797782400LL;           /* 20 Dec 2026, 16:00 UTC: a root's stamp */
	const long long boot = 1796936910LL;            /* 10 Dec 2026: the sweetepoch= of that day's BOOT image */
	const long long y1970 = 5, y2018 = 1518954078LL;
	const long long day = 86400, year = 366 * day;

	/* the floor */
	is("no build time: no floor", clock_floor_pick(0, build), 0);
	is("no save: the build", clock_floor_pick(build, 0), build);
	is("a save before the build: the build", clock_floor_pick(build, build - day), build);
	is("a 1970 save: the build", clock_floor_pick(build, y1970), build);
	is("a 2018 save (the unset hardware clock's year): the build", clock_floor_pick(build, y2018), build);
	is("a save after the build: the save", clock_floor_pick(build, build + 3 * day), build + 3 * day);
	is("a save ten years on, to the second: the save", clock_floor_pick(build, build + CLOCK_FLOOR_MAX_AHEAD),
	    build + CLOCK_FLOOR_MAX_AHEAD);
	is("a save past ten years: the build", clock_floor_pick(build, build + CLOCK_FLOOR_MAX_AHEAD + 1), build);
	is("a save in 2090: the build", clock_floor_pick(build, build + 60 * year), build);
	is("a negative save: the build", clock_floor_pick(build, -1), build);
	is("a negative build: no floor", clock_floor_pick(-1, build), 0);

	/* raising: never backwards */
	is("behind the floor (sweetepoch of ten days ago): raised", clock_floor_raise(boot, build), build);
	is("1970: raised", clock_floor_raise(y1970, build), build);
	is("at the floor: left", clock_floor_raise(build, build), 0);
	is("past the floor: left (never lowered)", clock_floor_raise(build + day, build), 0);
	is("far past the floor: left (never lowered)", clock_floor_raise(build + 60 * year, build), 0);
	is("no floor: left", clock_floor_raise(boot, 0), 0);

	/* what is written down */
	is("newer than the save, after the build: kept", clock_floor_keep(build + day, build, build + 1), 1);
	is("nothing saved yet: kept", clock_floor_keep(build + 1, build, 0), 1);
	is("the same as the save: not kept", clock_floor_keep(build + day, build, build + day), 0);
	is("older than the save: not kept (the file never goes back)", clock_floor_keep(build + 1, build, build + day), 0);
	is("before the build (the clock not yet raised): not kept", clock_floor_keep(boot, build, 0), 0);
	is("1970: not kept", clock_floor_keep(y1970, build, 0), 0);
	is("past ten years: not kept (the next boot would not believe it)",
	    clock_floor_keep(build + CLOCK_FLOOR_MAX_AHEAD + 1, build, 0), 0);
	is("no build time: not kept", clock_floor_keep(build, 0, 0), 0);

	/* what is kept is what the next boot believes, and the boot after a save never starts behind it */
	for (long long now = build - 2 * day; now < build + 12 * year; now += 37 * day + 11) {
		for (long long saved = 0; saved < build + 12 * year; saved += 401 * day + 7) {
			if (clock_floor_keep(now, build, saved)) {
				is("a kept time is the next floor", clock_floor_pick(build, now), now);
			}
			long long floor = clock_floor_pick(build, saved), to = clock_floor_raise(now, floor);

			if (to != 0 && to <= now) {
				failed++;
				printf("FAIL raised backwards: now %lld to %lld\n", now, to);
			}
			if (floor < build) {
				failed++;
				printf("FAIL floor %lld before the build\n", floor);
			}
			if (floor > build + CLOCK_FLOOR_MAX_AHEAD) {
				failed++;
				printf("FAIL floor %lld past the bound\n", floor);
			}
		}
	}
	printf(failed ? "clock-floor: %d FAILED\n" : "clock-floor: all passed\n", failed);
	return failed != 0;
}
