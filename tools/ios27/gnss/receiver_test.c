/*
 * SPDX-License-Identifier: MIT-0
 * receiver_test.c: the receiver's loop (receiver_loop.c) with both back ends on a computer, the time made up. The S9's
 * against a stand-in for its chip library that writes down every call: the order of them is what the S9 is known to work
 * with and must stay. The Pixel 10's against a made-up chip behind a made-up device. Run by receiver-test.sh.
 */
#include "gnss_bringup.h"
#include "kepler/sim_chip.h"
#include "nmea_fix.h"
#include "provider.h"
#include "receiver.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n%s\n", __func__, __LINE__, #c, trace); exit(1); } } while (0)

/* ---- the provider, and the time ----------------------------------------------------------------------------------- */

static char trace[60000];
static bool wants, leaving;
static enum provider_rx rx;
static uint64_t now;
static unsigned fixes;
static struct gw_fix last;

static void
note(const char *fmt, ...)
{
	size_t n = strlen(trace);
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(trace + n, sizeof(trace) - n, fmt, ap);
	va_end(ap);
}

bool provider_wants(void) { return wants; }
bool provider_leaving(void) { return leaving; }
enum provider_rx provider_rx(void) { return rx; }
const char *provider_rx_name(void) { return (const char *[]){ "off", "starting", "searching", "failed" }[rx]; }
void provider_note_rx(enum provider_rx r) { rx = r; note("(%s)\n", provider_rx_name()); }
void provider_set_rx(enum provider_rx r) { rx = r; note("[%s]\n", provider_rx_name()); }
void provider_fix(const struct gw_fix *f) { fixes++; last = *f; }
uint64_t provider_now_ns(void) { return now; }
void provider_sleep(unsigned ms) { now += ms * 1000000ull; }

void
provider_say(const char *fmt, ...)
{
	char s[600];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(s, sizeof(s), fmt, ap);
	va_end(ap);
	note("say %s\n", s);
}

static void
fresh(void)
{
	trace[0] = 0;
	wants = leaving = false;
	rx = RX_OFF;
	fixes = 0;
	now += 1000000000;
}

static void
run(struct receiver_loop *l, double seconds)
{
	uint64_t end = now + (uint64_t)(seconds * 1e9);

	while (now < end && receiver_step(l)) { }
}

/* ---- the S9 ------------------------------------------------------------------------------------------------------- */

static const struct gc_events *events;
static bool no_device, no_esw, no_power, no_search, device_fails, sky, tracked;

int gc_open(const struct gc_events *ev) { events = ev; note("open\n"); return no_device ? -1 : 0; }
void gc_close(void) { note("close\n"); }
int gb_find_esw(const char *dir, struct gb_esw *e) { (void)e; note("esw %s\n", dir); return no_esw ? -1 : 3; }
const char *gb_power_on(const struct gb_esw *e) { (void)e; note("power\n"); return no_power ? "the patch" : NULL; }
int gb_search_start(bool multi) { note("search%s\n", multi ? " multi" : ""); return no_search ? -1 : 0; }
int gb_search_stop(void) { note("search off\n"); return 0; }

int
gc_poll(double seconds)
{
	static unsigned polls;
	char b[400], line[300];

	if (seconds != 0.5) note("poll %.0f\n", seconds);
	now += (uint64_t)(seconds * 1e9);
	if (device_fails) return -1;
	if (tracked) events->text("GPS, 5, 50.0, 4, 40.0, 10, 5, 5", NULL);
	if (sky && ++polls % 2 == 0 && nf_test_epoch(1797942896000ll + (int64_t)(now / 1000000), 0.5, 0.5, b, sizeof(b))) {
		char *save;
		for (char *s = strtok_r(b, "\r\n", &save); s != NULL; s = strtok_r(NULL, "\r\n", &save)) {
			snprintf(line, sizeof(line), "ONCHIP_NMEA[0][%s", s);
			events->text(line, NULL);
		}
	}
	return 0;
}

static void
s9_scenes(void)
{
	static const struct receiver_options o = { "/esw", 120, false };
	struct receiver_loop l = { .r = &receiver_s9 };

	receiver_s9.options(&o);
	fresh();
	run(&l, 3);
	CHECK(trace[0] == 0);           /* nobody wants it: nothing touched */
	wants = true;
	no_device = true; run(&l, 1);
	no_device = false; no_esw = true; run(&l, 31);
	no_esw = false; no_power = true; run(&l, 31);
	no_power = false; no_search = true; run(&l, 31);
	no_search = false;
	run(&l, 160);                   /* nothing tracked: one restart of the search after 120 s */
	tracked = true; run(&l, 130);
	tracked = false; sky = true; run(&l, 5);
	wants = false; run(&l, 3);      /* off, but powered and open */
	wants = true; run(&l, 4);       /* on again without a second bring-up */
	device_fails = true; run(&l, 1);
	device_fails = false; run(&l, 10);
	sky = false;
	device_fails = true; run(&l, 0.5);
	wants = false; device_fails = false; run(&l, 1);
	wants = true; run(&l, 1);       /* wanted anew: at once */
	CHECK(rx == RX_SEARCHING);
	leaving = true; run(&l, 1);
}

static void
test_s9(void)
{
	static const char *const expect =
	    "[starting]\nopen\nsay receiver: open /dev/hakios-gnss failed; again in 30 s\n(failed)\n"
	    "[starting]\nopen\nesw /esw\nsay receiver: no ESW failed; again in 30 s\nclose\n(failed)\n"
	    "[starting]\nopen\nesw /esw\npower\nsay receiver: the patch failed; again in 30 s\nclose\n(failed)\n"
	    "[starting]\nopen\nesw /esw\npower\nsearch\nsay receiver: gnss_start failed; again in 30 s\nclose\n(failed)\n"
	    "[starting]\nopen\nesw /esw\npower\nsearch\nsay receiver: searching\n[searching]\n"
	    "say receiver searching: stage 0, GPS det 0/0 PR 0, GLO 0/0, GAL 0/0, BDS 0/0, NMEA 0 (bad 0), epochs 0, fixes 0, "
	    "used 0, HDOP 0.0, best C/N0 -1\n";

	s9_scenes();
	CHECK(strncmp(trace, expect, strlen(expect)) == 0);
	CHECK(strstr(trace, "search off\npoll 5\nsearch\n") != NULL);
	CHECK(strstr(strstr(trace, "search off\npoll 5\nsearch\n") + 20, "poll 5") == NULL);     /* tracked: left alone */
	CHECK(strstr(trace, "search off\npoll 2\nsay receiver: stopped (5 epochs, 5 with a fix)\n[off]\n"
	    "[starting]\nsearch\nsay receiver: searching\n[searching]\n"
	    "say receiver: the device failed\nclose\n(failed)\n[starting]\nopen\nesw /esw\npower\nsearch\n") != NULL);
	CHECK(strstr(trace, "close\n(failed)\n(off)\n[starting]\nopen\n") != NULL);
	CHECK(strstr(trace, "search off\npoll 2\nclose\nsay exit (0 epochs, 0 with a fix)\n") != NULL);
	CHECK(fixes >= 9 && fabs(last.lat - 0.5) < 1e-9 && last.leap_seconds == 18);
}

/* ---- the Pixel 10 ------------------------------------------------------------------------------------------------- */

static struct sim_chip chip;
static uint8_t pipe_b[60000];
static size_t pipe_n;
static bool absent, asleep, bus_gone;
static int opens, closes;
static uint64_t next_nav;

static void
to_host(const uint8_t *b, size_t n)
{
	memcpy(pipe_b + pipe_n, b, n);
	pipe_n += n;
	n = -n & 63;                    /* the wire carries whole pieces, filled up with zeros */
	memset(pipe_b + pipe_n, 0, n);
	pipe_n += n;
}

int
dev_open(const char *path, int flags, ...)
{
	(void)flags;
	CHECK(strcmp(path, "/dev/hakios-kepler") == 0);
	if (absent) return -1;
	opens++;
	return 40;
}

int dev_close(int fd) { CHECK(fd == 40); closes++; pipe_n = 0; return 0; }

ssize_t
dev_write(int fd, const void *b, size_t n)
{
	CHECK(fd == 40 && opens == closes + 1);
	if (asleep) { now += 5000000000ull; errno = ETIMEDOUT; return -1; }
	sim_take(&chip, b, n);
	return (ssize_t)n;
}

ssize_t
dev_read(int fd, void *b, size_t n)
{
	CHECK(fd == 40 && opens == closes + 1);
	if (bus_gone) { errno = EIO; return -1; }
	if (chip.period_ms != 0 && now >= next_nav) {
		struct sim_nav v = sim_good;

		if (!sky) v.validity = 1;
		sim_navigate(&chip, &v);
		next_nav = now + chip.period_ms * 1000000ull;
	}
	if (pipe_n == 0) { errno = EAGAIN; return -1; }
	if (n > pipe_n) n = pipe_n;
	if (n > 100) n = 100;
	memcpy(b, pipe_b, n);
	memmove(pipe_b, pipe_b + n, pipe_n -= n);
	return (ssize_t)n;
}

static void
test_kepler(void)
{
	struct receiver_loop l = { .r = &receiver_kepler };

	fresh();
	chip.to_host = to_host;
	sky = false;
	run(&l, 3);
	CHECK(trace[0] == 0 && opens == 0);
	/* no device; then a chip nobody started: said, no position, tried again */
	wants = absent = true;
	run(&l, 1);
	CHECK(strstr(trace, "receiver: open /dev/hakios-kepler failed; again in 30 s\n(failed)\n") && rx == RX_FAILED);
	absent = false; asleep = true;
	run(&l, 36);
	CHECK(strstr(trace, "its firmware comes through the modem) failed; again") && opens == 1 && closes == 1 && rx == RX_FAILED);
	CHECK(fixes == 0);
	/* started, and searching; nothing given before the chip has a fix */
	asleep = false; trace[0] = 0;
	run(&l, 40);
	CHECK(strstr(trace, "[starting]\nsay chip: the chip's positioning service is open\nsay receiver: searching\n[searching]\n"));
	CHECK(rx == RX_SEARCHING && fixes == 0 && chip.period_ms == 1000);
	sky = true;
	run(&l, 10);
	CHECK(fixes >= 9 && fixes <= 11 && fabs(last.lat - 0.5) < 1e-9 && fabs(last.lon + 1.25) < 1e-9);
	run(&l, 60);
	CHECK(strstr(trace, "say receiver searching: session ready, messages "));
	CHECK(strstr(trace, "used 9 of 0 in view") && strstr(trace, "0.5") == NULL && strstr(trace, "1.25") == NULL);
	/* off: the chip told, the device kept; on again without a second opening */
	wants = false;
	run(&l, 5);
	CHECK(rx == RX_OFF && chip.period_ms == 0 && opens == 2 && closes == 1 && strstr(trace, "with a fix)\n[off]\n"));
	fixes = 0;
	run(&l, 5);
	CHECK(fixes == 0);
	wants = true;
	run(&l, 5);
	CHECK(rx == RX_SEARCHING && fixes >= 4 && opens == 2 && chip.opens == 1);
	/* the bus goes: closed, tried again after 5 s */
	bus_gone = true;
	run(&l, 0.5);
	CHECK(rx == RX_FAILED && closes == 2 && strstr(trace, "the device failed\n(failed)\n"));
	bus_gone = false;
	run(&l, 8);
	CHECK(rx == RX_SEARCHING && opens == 3);
	/* the chip goes silent for good */
	wants = false; run(&l, 3);
	chip.dead = true; wants = true; fixes = 0; trace[0] = 0;
	run(&l, 15);
	CHECK(strstr(trace, "say chip: the chip does not answer\nsay receiver: the device failed\n(failed)\n") && fixes == 0);
	/* it takes the opening but never answers */
	chip.dead = false; chip.mute = true; trace[0] = 0;
	run(&l, 40);
	CHECK(strstr(trace, "gave no answer\nsay receiver: talking to the chip failed; again in 30 s\n"));
	chip.mute = false;
	run(&l, 35);
	CHECK(rx == RX_SEARCHING);
	leaving = true;
	run(&l, 1);
	CHECK(chip.period_ms == 0 && chip.qos_req[9] == 1 && opens == closes && strstr(trace, "say exit ("));
}

int
main(void)
{
	test_s9();
	test_kepler();
	printf("receiver_test: all passed\n");
	return 0;
}
