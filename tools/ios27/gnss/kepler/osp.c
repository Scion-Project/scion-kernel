/* SPDX-License-Identifier: MIT-0 */
/* osp.c: osp.h says what this is. */
#include "osp.h"
#include "le.h"
#include "../nmea_fix.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* 67,1, bytes from its start. Lengths in cm, speeds in cm/s, angles in 1e-7 (position) or 0.01 degrees (course) */
enum {
	NAV_VALIDITY = 0,               /* 0: the fix is valid */
	NAV_INFO = 4,                   /* low three bits: how it was found; bit 12: the speed is not valid */
	NAV_TOW_MS = 10,                /* GPS time of the week */
	NAV_SUB_MS = 14,                /* ns on top of it */
	NAV_YEAR = 22, NAV_MONTH = 24, NAV_DAY = 25, NAV_HOUR = 26, NAV_MINUTE = 27, NAV_MS = 28,      /* UTC */
	NAV_LEAP = 30,
	NAV_LAT = 52, NAV_LON = 56, NAV_ALT_ELLIPSOID = 60, NAV_ALT_SEA = 64,
	NAV_SPEED = 68, NAV_COURSE = 70,
	NAV_EHPE = 84, NAV_EVPE = 88, NAV_EHVE = 92,
	NAV_HDOP = 96,                  /* in fifths */
	NAV_SATS = 99,
	NAV_MIN = 100,
};
enum { INFO_HOW = 7, INFO_NO_SPEED = 1 << 12 };
enum { HOW_KF_3 = 3, HOW_KF_4 = 4, HOW_LSQ_2D = 5, HOW_LSQ_3D = 6 };            /* 7: dead reckoning, 0..2: none */

/* 67,16 */
enum { SATS_PAGE = 14, SATS_HEAD = 16, SAT = 12, SAT_CN0 = 6, SATS_A_PAGE = 15 };

enum { WEEK_MS = 7 * 86400 * 1000, LEAP_MIN = 10, LEAP_MAX = 40, FIRST_YEAR = 2024, LAST_YEAR = 2079 };

static double cm(const uint8_t *p) { return (int32_t)le32(p) / 100.0; }

size_t
osp_pos_req(uint8_t b[OSP_REQUEST_MAX], uint32_t period_ms)
{
	memset(b, 0, OSP_REQUEST_MAX);
	b[9] = 10;                              /* the session's number: the phone's program starts at 10 */
	if (period_ms != 0) {
		put32(b, period_ms);
		put16(b + 5, 0xffff);           /* status and measurement messages wanted: all. The chip sends what it has */
		put16(b + 7, 0xffff);
	}
	return 13;
}

size_t
osp_qos_req(uint8_t b[OSP_REQUEST_MAX], bool done)
{
	memset(b, 0, OSP_REQUEST_MAX);
	b[9] = done;
	b[10] = !done;                          /* speed wanted */
	return 11;
}

/* the UTC date in it as ms since 1970; false: not a date */
static bool
utc_ms(const uint8_t *b, int64_t *ms)
{
	unsigned y = le16(b + NAV_YEAR), mo = b[NAV_MONTH], d = b[NAV_DAY], h = b[NAV_HOUR], mi = b[NAV_MINUTE], s = le16(b + NAV_MS);

	if (y < FIRST_YEAR || y > LAST_YEAR || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || s >= 61000) return false;
	*ms = (nf_days_from_civil((int)y, (int)mo, (int)d) * 86400 + h * 3600 + mi * 60) * 1000 + s;
	return true;
}

/* GPS time from the date and the leap seconds, and only if the time of the week in the same message agrees */
static bool
gps_time(const uint8_t *b, struct gw_fix *f)
{
	int64_t utc, gps, off;

	f->leap_seconds = b[NAV_LEAP];
	if (f->leap_seconds < LEAP_MIN || f->leap_seconds > LEAP_MAX || !utc_ms(b, &utc)) return false;
	gps = utc - GPS_EPOCH_UNIX * 1000 + f->leap_seconds * 1000;
	off = llabs(gps % WEEK_MS - (int64_t)le32(b + NAV_TOW_MS));
	if (off > 1000 && off < WEEK_MS - 1000) return false;
	f->gps_time_ns = (uint64_t)gps * 1000000u;
	return true;
}

static void
speed(const uint8_t *b, struct gw_fix *f)
{
	if ((le32(b + NAV_INFO) & INFO_NO_SPEED) || le16(b + NAV_EHVE) == 0) return;
	f->has_speed = true;
	f->speed = le16(b + NAV_SPEED) / 100.0;
	f->speed_acc = le16(b + NAV_EHVE) / 100.0;
	if (f->speed <= 0.5 || le16(b + NAV_COURSE) >= 36000) return;           /* standing still: a course is noise */
	f->has_course = true;
	f->course = le16(b + NAV_COURSE) / 100.0;
	f->course_acc = f->speed_acc < f->speed ? atan(f->speed_acc / f->speed) * 180 / 3.14159265358979 : 180;
}

enum osp_nav
osp_nav_fix(const uint8_t *b, size_t n, uint64_t received_ns, struct gw_fix *out, unsigned *used)
{
	struct gw_fix f = { .received_ns = received_ns };
	unsigned how;

	*used = 0;
	if (n < NAV_MIN) return OSP_NONSENSE;
	*used = b[NAV_SATS];
	how = le32(b + NAV_INFO) & INFO_HOW;
	if (le32(b + NAV_VALIDITY) != 0 || how == 0) return OSP_NO_FIX;
	if (how < HOW_KF_3 || how > HOW_LSQ_3D || *used < 3) return OSP_NOT_MEASURED;
	if (!gps_time(b, &f)) return OSP_NONSENSE;
	f.lat = (int32_t)le32(b + NAV_LAT) * 1e-7;
	f.lon = (int32_t)le32(b + NAV_LON) * 1e-7;
	f.hacc_major = f.hacc_minor = le32(b + NAV_EHPE) / 100.0;       /* the chip's own estimate; 0 is refused below */
	f.has_alt = (how == HOW_KF_4 || how == HOW_LSQ_3D) && *used >= 4 && le32(b + NAV_EVPE) != 0;
	if (f.has_alt) {
		f.alt_wgs84 = cm(b + NAV_ALT_ELLIPSOID);
		f.undulation = f.alt_wgs84 - cm(b + NAV_ALT_SEA);
		f.vacc = le32(b + NAV_EVPE) / 100.0;
	}
	f.content = f.has_alt ? GW_CONTENT_3D : GW_CONTENT_2D;
	f.reliability = b[NAV_HDOP] == 0 ? GW_REL_LOW : nf_reliability(b[NAV_HDOP] / 5.0);
	speed(b, &f);
	if (!gw_fix_ok(&f)) return OSP_NONSENSE;
	*out = f;
	return OSP_FIX;
}

bool
osp_nav_sats(const uint8_t *b, size_t n, struct osp_sats *s)
{
	size_t here;

	if (n < SATS_HEAD) return false;
	here = (n - SATS_HEAD) / SAT;
	if (here > SATS_A_PAGE) return false;
	*s = (struct osp_sats){ .first = (b[SATS_PAGE] & 15) == 1 };
	for (size_t i = 0; i < here; i++) {
		const uint8_t *sat = b + SATS_HEAD + i * SAT;
		double cn0 = le16(sat + SAT_CN0) / 10.0;

		if (le16(sat) == 0) continue;
		s->listed++;
		if (cn0 > s->best_cn0 && cn0 < 100) s->best_cn0 = cn0;
	}
	return true;
}
