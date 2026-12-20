/* SPDX-License-Identifier: MIT-0 */
/*
 * scion-clockd -- the calendar's floor, from the root (org.scion.clockd, RunAtLoad).
 *
 * At start: the clock is raised (never lowered) to the newer of the root's build time
 * (/usr/local/share/scion/clock-build, written by steps.d/42-clock.sh) and the last time this daemon saved
 * (/private/var/db/scion-clock/last), and one line on the console says what the clock was and what it is now.
 * After that: every five minutes, and when asked to stop, the time is saved if it is newer than what is there.
 * So a restart resumes within minutes of the real time, and a newly installed root at the time it was built,
 * instead of at sweetepoch= (when the BOOT image was made). Apple's timed still corrects the rest from the network.
 * The rules are clock_floor.h's. The idea of a floor from what the volumes know is ios-hyper's ("The clock no
 * longer starts in 1970", process 1 there); no code of theirs is here.
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "clock_floor.h"

#ifndef CLOCK_FLOOR_COMPILED
#define CLOCK_FLOOR_COMPILED 0          /* build.sh gives the time of the build: the floor when the root has no stamp */
#endif

#define BUILD_FILE      "/usr/local/share/scion/clock-build"
#define SAVE_DIR        "/private/var/db/scion-clock"
#define SAVE_FILE       SAVE_DIR "/last"
#define SAVE_EVERY      300

/*
 * CLOCK_FLOOR_TEST (tools/clock-floor-test.sh, on the host): the files are argv's (BUILD-FILE SAVE-FILE), the clock is
 * what argv says (NOW) and is not set, the line is printed, the time is saved once and the program ends.
 */
#ifdef CLOCK_FLOOR_TEST
static const char *build_file, *save_file;
static int64_t test_now;
#define THE_BUILD_FILE  build_file
#define THE_SAVE_FILE   save_file
#define THE_TIME()      test_now
#else
#define THE_BUILD_FILE  BUILD_FILE
#define THE_SAVE_FILE   SAVE_FILE
#define THE_TIME()      ((int64_t)time(NULL))
#endif

static volatile sig_atomic_t stop;

static void
say(const char *format, ...)
{
	char line[320];
	va_list ap;
	int n, fd;

	va_start(ap, format);
	n = vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	if (n > (int)sizeof(line) - 1) {
		n = (int)sizeof(line) - 1;
	}
	fd = open("/dev/console", O_WRONLY);
	if (fd >= 0) {
		(void)write(fd, line, (size_t)n);
		close(fd);
	}
	(void)write(2, line, (size_t)n);
}

/* a file holding one decimal number of seconds since 1970; 0 when it is not there or is not that */
static int64_t
read_seconds(const char *path)
{
	char text[32];
	int fd = open(path, O_RDONLY);
	ssize_t got;
	char *end;
	long long v;

	if (fd < 0) {
		return 0;
	}
	got = read(fd, text, sizeof(text) - 1);
	close(fd);
	if (got <= 0) {
		return 0;
	}
	text[got] = '\0';
	errno = 0;
	v = strtoll(text, &end, 10);
	if (errno != 0 || end == text || v <= 0 || (*end != '\0' && *end != '\n')) {
		return 0;
	}
	return (int64_t)v;
}

/* written whole beside the file and renamed over it: a cut-off write leaves the old time, not half a number */
static int
write_seconds(const char *path, int64_t seconds)
{
	char tmp[128], text[32];
	int fd, n;

	snprintf(tmp, sizeof(tmp), "%s.new", path);
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		return -1;
	}
	n = snprintf(text, sizeof(text), "%lld\n", (long long)seconds);
	if (write(fd, text, (size_t)n) != n || fsync(fd) != 0) {
		close(fd);
		unlink(tmp);
		return -1;
	}
	close(fd);
	return rename(tmp, path);
}

static const char *
date_of(int64_t seconds, char *text, size_t size)
{
	time_t t = (time_t)seconds;
	struct tm tm;

	if (gmtime_r(&t, &tm) == NULL || strftime(text, size, "%Y-%m-%d %H:%M:%S UTC", &tm) == 0) {
		snprintf(text, size, "%lld", (long long)seconds);
	}
	return text;
}

static void
on_stop(int signal_number)
{
	(void)signal_number;
	stop = 1;
}

static void
save_now(int64_t build)
{
	int64_t now = THE_TIME(), saved = read_seconds(THE_SAVE_FILE);

	if (clock_floor_keep(now, build, saved)) {
		(void)write_seconds(THE_SAVE_FILE, now);
	}
}

/* the clock set to `to`; on the host test only noted, so the save below sees the raised time */
static int
set_clock(int64_t to)
{
#ifdef CLOCK_FLOOR_TEST
	test_now = to;
	return 0;
#else
	struct timeval tv = { .tv_sec = (time_t)to, .tv_usec = 0 };

	return settimeofday(&tv, NULL);
#endif
}

int
main(int argc, char **argv)
{
	int64_t stamp, build, saved, now, floor, to;
	char a[40], b[40];
	struct sigaction act;

#ifdef CLOCK_FLOOR_TEST
	if (argc != 4) {
		fprintf(stderr, "usage: %s BUILD-FILE SAVE-FILE NOW\n", argv[0]);
		return 2;
	}
	build_file = argv[1];
	save_file = argv[2];
	test_now = strtoll(argv[3], NULL, 10);
#else
	(void)argc;
	(void)argv;
	(void)mkdir(SAVE_DIR, 0755);
#endif
	stamp = read_seconds(THE_BUILD_FILE);
	build = stamp > CLOCK_FLOOR_COMPILED ? stamp : CLOCK_FLOOR_COMPILED;
	saved = read_seconds(THE_SAVE_FILE);
	now = THE_TIME();
	floor = clock_floor_pick(build, saved);
	to = clock_floor_raise(now, floor);
	if (to != 0) {
		if (set_clock(to) == 0) {
			say("scion-clockd: the clock said %s; raised to %s (%s)\n", date_of(now, a, sizeof(a)),
			    date_of(to, b, sizeof(b)), floor == saved ? "the last time saved on this phone"
			    : stamp >= CLOCK_FLOOR_COMPILED && stamp != 0 ? "when this root was built" : "when this program was built");
		} else {
			say("scion-clockd: the clock said %s and could not be raised to %s: settimeofday errno %d\n",
			    date_of(now, a, sizeof(a)), date_of(to, b, sizeof(b)), errno);
		}
	} else {
		say("scion-clockd: the clock says %s, not behind the floor %s: left alone\n", date_of(now, a, sizeof(a)),
		    floor != 0 ? date_of(floor, b, sizeof(b)) : "(none known)");
	}

#ifdef CLOCK_FLOOR_TEST
	save_now(build);
	(void)act;
	(void)on_stop;
	return 0;
#endif
	memset(&act, 0, sizeof(act));
	act.sa_handler = on_stop;       /* no SA_RESTART: the sleep below ends, the time is saved, and we leave */
	sigaction(SIGTERM, &act, NULL);
	sigaction(SIGINT, &act, NULL);
	while (!stop) {
		save_now(build);
		sleep(SAVE_EVERY);
	}
	save_now(build);
	return 0;
}
