/*
 * SPDX-License-Identifier: MIT-0
 * gpsd_wire_test: host test of gpsd_wire.c and nmea_fix.c (run by gpsd-wire-test.sh, which also puts faults into copies
 * of both and checks that each is caught). What gpsd_wire builds is decoded again here by a separate reader and checked
 * field by field against the numbers and types in docs/ios27/GPSD-PROTOCOL.md. Positions are made-up values.
 */
#define _GNU_SOURCE
#include "gpsd_wire.h"
#include "nmea_fix.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static int fails, checks;
#define CHECK(what, cond) do { checks++; if (!(cond)) { fails++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

/* ---- an independent protobuf reader: field `f`'s first occurrence ---- */
struct pf { int wt; uint64_t v; const uint8_t *p; size_t n; double d; float s; };

static bool
rd_varint(const uint8_t *b, size_t n, size_t *i, uint64_t *v)
{
	*v = 0;
	for (int sh = 0; sh < 70 && *i < n; sh += 7) {
		uint8_t c = b[(*i)++];
		*v |= (uint64_t)(c & 0x7f) << sh;
		if (!(c & 0x80)) return true;
	}
	return false;
}

/* 1 found, 0 absent, -1 malformed */
static int
field(const uint8_t *b, size_t n, int want, struct pf *o)
{
	size_t i = 0;

	while (i < n) {
		uint64_t k, v = 0;
		struct pf x = { 0 };

		if (!rd_varint(b, n, &i, &k)) return -1;
		x.wt = (int)(k & 7);
		switch (x.wt) {
		case 0: if (!rd_varint(b, n, &i, &v)) return -1; x.v = v; break;
		case 1: if (n - i < 8) return -1; memcpy(&x.d, b + i, 8); memcpy(&x.v, b + i, 8); i += 8; break;
		case 5: if (n - i < 4) return -1; memcpy(&x.s, b + i, 4); i += 4; break;
		case 2:
			if (!rd_varint(b, n, &i, &v) || v > n - i) return -1;
			x.p = b + i; x.n = (size_t)v; i += (size_t)v;
			break;
		default: return -1;
		}
		if ((int)(k >> 3) == want) { *o = x; return 1; }
	}
	return 0;
}

static bool
is_varint(const uint8_t *b, size_t n, int f, uint64_t want)
{
	struct pf x;
	return field(b, n, f, &x) == 1 && x.wt == 0 && x.v == want;
}

static bool
is_double(const uint8_t *b, size_t n, int f, double want)
{
	struct pf x;
	return field(b, n, f, &x) == 1 && x.wt == 1 && fabs(x.d - want) < 1e-9;
}

static bool
sub(const uint8_t *b, size_t n, int f, const uint8_t **p, size_t *pn)
{
	struct pf x;
	if (field(b, n, f, &x) != 1 || x.wt != 2) return false;
	*p = x.p; *pn = x.n;
	return true;
}

static bool
absent(const uint8_t *b, size_t n, int f)
{
	struct pf x;
	return field(b, n, f, &x) == 0;
}

static const char *
sum(const char *body)
{
	static char out[8][400];
	static int k;
	unsigned x = 0;
	char *o = out[k++ & 7];

	for (const char *p = body + 1; *p; p++) x ^= (unsigned char)*p;
	snprintf(o, 400, "%s*%02X\r\n", body, x);
	return o;
}

static struct gw_fix
good_fix(void)
{
	struct gw_fix f = { 0 };

	f.gps_time_ns = 1450000000000000000ULL;
	f.leap_seconds = 18;
	f.received_ns = 123456789012ULL;
	f.lat = 12.5;
	f.lon = -45.25;
	f.has_alt = true;
	f.alt_wgs84 = 150;
	f.undulation = 40;
	f.vacc = 12;
	f.hacc_major = f.hacc_minor = 6;
	f.reliability = GW_REL_MEDIUM;
	f.content = GW_CONTENT_3D;
	f.has_speed = f.has_course = true;
	f.speed = 2;
	f.speed_acc = 0.7;
	f.course = 90;
	f.course_acc = 10;
	return f;
}

static void
test_wire(void)
{
	struct gw_buf w = { 0 };
	const uint8_t *p, *q;
	size_t pn, qn;
	uint64_t big = 0x0123456789abcdefULL;

	gw_response(&w, GW_REQ_START, big, GW_RESULT_SUCCESS);
	CHECK("response: request type in 1", is_varint(w.b, w.n, 1, GW_REQ_START));
	CHECK("response: time in 2 (a 64-bit varint)", is_varint(w.b, w.n, 2, big));
	CHECK("response: result in 3", is_varint(w.b, w.n, 3, GW_RESULT_SUCCESS));
	gw_free(&w);

	gw_status(&w, 77, 1000, 2000, true, false, true);
	CHECK("status: type 2 in 1", is_varint(w.b, w.n, 1, GW_IND_STATUS));
	CHECK("status: time in 3", is_varint(w.b, w.n, 3, 77));
	CHECK("status: submessage in 9", sub(w.b, w.n, 9, &p, &pn));
	CHECK("status: uptimes 1, 2", is_varint(p, pn, 1, 1000) && is_varint(p, pn, 2, 2000));
	CHECK("status: initialized, busy, active 3-5", is_varint(p, pn, 3, 1) && is_varint(p, pn, 4, 0) && is_varint(p, pn, 5, 1));
	gw_free(&w);

	gw_completed(&w, GW_IND_START_COMPLETED, GW_REQ_START, 5, GW_RESULT_SUCCESS);
	CHECK("start completed: type 22, request 1", is_varint(w.b, w.n, 1, 22) && is_varint(w.b, w.n, 2, GW_REQ_START));
	CHECK("start completed: status in 22", is_varint(w.b, w.n, 22, GW_RESULT_SUCCESS) && absent(w.b, w.n, 20));
	gw_free(&w);
	gw_completed(&w, GW_IND_STOP_COMPLETED, GW_REQ_STOP, 5, GW_RESULT_SUCCESS);
	CHECK("stop completed: status in 20", is_varint(w.b, w.n, 1, 20) && is_varint(w.b, w.n, 20, GW_RESULT_SUCCESS));
	gw_free(&w);

	struct gw_fix f = good_fix();
	CHECK("pvtm: built", gw_pvtm(&w, &f, 99));
	CHECK("pvtm: type 1, time 3", is_varint(w.b, w.n, 1, GW_IND_PVTM) && is_varint(w.b, w.n, 3, 99));
	CHECK("pvtm: fix in 4", sub(w.b, w.n, 4, &p, &pn));
	CHECK("fix: estimation 5 = filtered", is_varint(p, pn, 5, GW_EST_FILTERED));
	CHECK("fix: time in 1", sub(p, pn, 1, &q, &qn));
	CHECK("time: GPS ns 1, leap 4, received 5", is_varint(q, qn, 1, f.gps_time_ns) && is_varint(q, qn, 4, 18) &&
	    is_varint(q, qn, 5, f.received_ns));
	CHECK("time: valid 3", is_varint(q, qn, 3, 1));
	CHECK("fix: position in 2", sub(p, pn, 2, &q, &qn));
	CHECK("position: lat 1, lon 2 (doubles)", is_double(q, qn, 1, 12.5) && is_double(q, qn, 2, -45.25));
	CHECK("position: alt 3, undulation 4, vacc 5", is_double(q, qn, 3, 150) && is_double(q, qn, 4, 40) && is_double(q, qn, 5, 12));
	CHECK("position: hacc 6, 7", is_double(q, qn, 6, 6) && is_double(q, qn, 7, 6));
	CHECK("position: reliability 10, content 12", is_varint(q, qn, 10, GW_REL_MEDIUM) && is_varint(q, qn, 12, GW_CONTENT_3D));
	CHECK("fix: velocity in 3", sub(p, pn, 3, &q, &qn));
	CHECK("velocity: speed 1, course 5", is_double(q, qn, 1, 2) && is_double(q, qn, 5, 90));
	gw_free(&w);

	f.has_alt = false;
	f.content = GW_CONTENT_2D;
	f.has_speed = f.has_course = false;
	CHECK("pvtm 2D: built", gw_pvtm(&w, &f, 1) && sub(w.b, w.n, 4, &p, &pn) && sub(p, pn, 2, &q, &qn));
	CHECK("pvtm 2D: no altitude, no velocity", absent(q, qn, 3) && absent(q, qn, 5) && absent(p, pn, 3));
	gw_free(&w);

	struct gw_fix bad;
	bad = good_fix(); bad.lat = 0; bad.lon = 0;
	CHECK("refused: 0,0", !gw_fix_ok(&bad) && !gw_pvtm(&w, &bad, 1) && w.n == 0);
	bad = good_fix(); bad.lat = 91;
	CHECK("refused: lat out of range", !gw_fix_ok(&bad));
	bad = good_fix(); bad.lon = NAN;
	CHECK("refused: NaN", !gw_fix_ok(&bad));
	bad = good_fix(); bad.hacc_major = 0;
	CHECK("refused: no accuracy", !gw_fix_ok(&bad));
	bad = good_fix(); bad.vacc = -1;
	CHECK("refused: bad vertical accuracy with altitude", !gw_fix_ok(&bad));
	bad = good_fix(); bad.gps_time_ns = 0;
	CHECK("refused: no time", !gw_fix_ok(&bad));
	bad = good_fix(); bad.content = 1;
	CHECK("refused: content not 2D/3D", !gw_fix_ok(&bad));

	/* requests: time 1, transaction 2, type 3; other fields skipped */
	static const uint8_t req[] = { 0x08, 0xe8, 0x07, 0x10, 0x05, 0x22, 0x02, 0x08, 0x01, 0x18, 0x22, 0x29, 1, 2, 3, 4, 5, 6, 7, 8 };
	struct gw_request r;
	CHECK("request read", gw_read_request(req, sizeof(req), &r));
	CHECK("request: time 1000, transaction 5, BUILD_DEVICE", r.time_ns == 1000 && r.transaction == 5 && r.type == 34 && r.has_type);
	CHECK("request: truncated refused", !gw_read_request(req, sizeof(req) - 1, &r));
	static const uint8_t longlen[] = { 0x18, 0x01, 0x22, 0x7f, 0x00 };
	CHECK("request: length past the end refused", !gw_read_request(longlen, sizeof(longlen), &r));
	static const uint8_t notype[] = { 0x08, 0x01 };
	CHECK("request: no type refused", !gw_read_request(notype, sizeof(notype), &r));
	CHECK("request names", strcmp(gw_request_name(GW_REQ_EXIT), "EXIT") == 0 && gw_request_name(999) == NULL);
}

static int64_t
unix_of(int y, int mo, int d, int h, int mi, int s)
{
	struct tm tm = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi, .tm_sec = s };
	return (int64_t)timegm(&tm);
}

static void
test_nmea(void)
{
	struct nf_state s;
	struct nf_epoch e;
	struct gw_fix f;

	nf_reset(&s);
	CHECK("GGA alone closes nothing", nf_feed(&s, sum("$GNGGA,123456.00,1230.000,N,04515.000,W,1,08,1.2,100.0,M,40.0,M,,"), &e) == 0);
	CHECK("GSA", nf_feed(&s, sum("$GNGSA,A,3,01,02,03,04,05,06,07,08,,,,,2.0,1.2,1.6"), &e) == 0);
	CHECK("RMC closes the epoch", nf_feed(&s, sum("$GNRMC,123456.00,A,1230.000,N,04515.000,W,3.888,270.0,181226,,,A"), &e) == 1);
	CHECK("epoch: valid, 3D, 8 used", e.valid && e.dim == 3 && e.sats_used == 8 && e.quality == 1);
	CHECK("epoch: lat/lon signs and minutes", fabs(e.lat - 12.5) < 1e-9 && fabs(e.lon + 45.25) < 1e-9);
	CHECK("epoch: time", e.unix_ms == unix_of(2026, 12, 18, 12, 34, 56) * 1000);
	CHECK("epoch: speed in m/s", e.has_speed && fabs(e.speed_mps - 3.888 * 0.514444) < 1e-6);
	CHECK("to fix", nf_to_fix(&e, 18, 42, &f));
	CHECK("fix: GPS time", f.gps_time_ns == (uint64_t)(unix_of(2026, 12, 18, 12, 34, 56) - 315964800 + 18) * 1000000000ULL);
	CHECK("fix: 3D with ellipsoid height", f.content == GW_CONTENT_3D && f.has_alt && fabs(f.alt_wgs84 - 140) < 1e-9 &&
	    fabs(f.undulation - 40) < 1e-9);
	CHECK("fix: accuracy from DOPs", fabs(f.hacc_major - 6) < 1e-9 && fabs(f.vacc - 8) < 1e-9 && f.reliability == GW_REL_HIGH);
	CHECK("fix: course", f.has_course && fabs(f.course - 270) < 1e-9);
	CHECK("counts", s.epochs == 1 && s.fixes == 1 && s.sentences == 3 && s.bad == 0);

	/* a GGA of another second is not merged into the RMC */
	CHECK("stale GGA", nf_feed(&s, sum("$GPGGA,120000.00,1230.000,S,04515.000,E,1,08,1.2,100.0,M,40.0,M,,"), &e) == 0);
	CHECK("RMC of another second", nf_feed(&s, sum("$GPRMC,120001.00,A,1230.000,S,04515.000,E,0.0,,181226,,,A"), &e) == 1);
	CHECK("not merged: no altitude, no satellites", !e.has_alt && e.sats_used == 0 && e.dim == 0);
	CHECK("south/east signs", fabs(e.lat + 12.5) < 1e-9 && fabs(e.lon - 45.25) < 1e-9);
	CHECK("RMC alone: 2D, wide", nf_to_fix(&e, 18, 1, &f) && f.content == GW_CONTENT_2D && f.hacc_major >= 50 &&
	    f.reliability == GW_REL_LOW);

	CHECK("RMC V: no fix", nf_feed(&s, sum("$GPRMC,120002.00,V,,,,,,,181226,,,N"), &e) == 1 && !e.valid && !nf_to_fix(&e, 18, 1, &f));
	nf_feed(&s, sum("$GNGGA,120003.00,1230.000,N,04515.000,W,1,03,9.0,100.0,M,40.0,M,,"), &e);
	nf_feed(&s, sum("$GNGSA,A,1,,,,,,,,,,,,,99.0,9.0,99.0"), &e);
	CHECK("GSA no fix: refused", nf_feed(&s, sum("$GNRMC,120003.00,A,1230.000,N,04515.000,W,0.0,,181226,,,A"), &e) == 1 &&
	    !nf_to_fix(&e, 18, 1, &f));
	nf_feed(&s, sum("$GNGGA,120004.00,1230.000,N,04515.000,W,1,05,3.0,100.0,M,40.0,M,,"), &e);
	nf_feed(&s, sum("$GNGSA,A,2,01,02,03,,,,,,,,,,4.0,3.0,3.0"), &e);
	CHECK("2D: no altitude", nf_feed(&s, sum("$GNRMC,120004.00,A,1230.000,N,04515.000,W,0.0,,181226,,,A"), &e) == 1 &&
	    nf_to_fix(&e, 18, 1, &f) && f.content == GW_CONTENT_2D && !f.has_alt && f.reliability == GW_REL_MEDIUM);

	unsigned bad = s.bad;
	CHECK("bad checksum refused", nf_feed(&s, "$GNRMC,120005.00,A,1230.000,N,04515.000,W,0.0,,181226,,,A*00", &e) == -1 && s.bad == bad + 1);
	CHECK("no checksum refused", nf_feed(&s, "$GNRMC,120005.00,A,1230.000,N,04515.000,W,0.0,,181226,,,A", &e) == -1);
	CHECK("bad minutes refused", nf_feed(&s, sum("$GNRMC,120005.00,A,1275.000,N,04515.000,W,0.0,,181226,,,A"), &e) == 1 && !e.valid);
	CHECK("bad date refused", nf_feed(&s, sum("$GNRMC,120005.00,A,1230.000,N,04515.000,W,0.0,,321326,,,A"), &e) == -1);
	CHECK("bad time refused", nf_feed(&s, sum("$GNRMC,126105.00,A,1230.000,N,04515.000,W,0.0,,181226,,,A"), &e) == -1);
	char longs[300];
	memset(longs, 'A', sizeof(longs));
	longs[0] = '$';
	memcpy(longs + 1, "GPRMC,", 6);
	longs[250] = 0;
	CHECK("overlong refused", nf_feed(&s, sum(longs), &e) == -1);
	CHECK("other sentences ignored", nf_feed(&s, sum("$GPGSV,1,1,01,01,45,090,40"), &e) == 0);
}

/* the made-up epochs scion-gnssd -T gives locationd go through the parser as the chip's would */
static void
test_made_up(void)
{
	static const double pts[][2] = { { 0.5, 0.5 }, { -33.25, 151.125 }, { 51.75, -0.375 }, { -12.5, -45.25 } };
	int64_t ms = unix_of(2026, 12, 18, 23, 59, 58) * 1000 + 250;
	char buf[400], *line, *save;
	struct nf_state s;
	struct nf_epoch e;
	struct gw_fix f;

	for (size_t i = 0; i < sizeof(pts) / sizeof(pts[0]); i++) {
		int closed = 0, r;

		nf_reset(&s);
		CHECK("made-up epoch written", nf_test_epoch(ms, pts[i][0], pts[i][1], buf, sizeof(buf)) > 0);
		if (i == 0) CHECK("made-up: NMEA's field widths", strstr(buf, ",0030.0000,N,00030.0000,E,") != NULL);
		for (line = strtok_r(buf, "\n", &save); line != NULL; line = strtok_r(NULL, "\n", &save))
			if ((r = nf_feed(&s, line, &e)) == 1) closed++;
			else CHECK("made-up sentence taken", r == 0);
		CHECK("made-up: one epoch, all sentences good", closed == 1 && s.sentences == 3 && s.bad == 0);
		CHECK("made-up: position", fabs(e.lat - pts[i][0]) < 1e-6 && fabs(e.lon - pts[i][1]) < 1e-6);
		CHECK("made-up: time", e.unix_ms == ms - 250 + 250 / 10 * 10);
		CHECK("made-up: 3D, 9 used", e.valid && e.dim == 3 && e.sats_used == 9 && e.has_alt);
		CHECK("made-up: a fix locationd takes", nf_to_fix(&e, 18, 1, &f) && f.content == GW_CONTENT_3D &&
		    f.hacc_major < 10 && f.vacc > 0 && f.reliability == GW_REL_HIGH);
	}
	CHECK("made-up: too small a buffer", nf_test_epoch(ms, 0.5, 0.5, buf, 100) == 0);
}

int
main(void)
{
	test_wire();
	test_nmea();
	test_made_up();
	printf("gpsd-wire-test: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
