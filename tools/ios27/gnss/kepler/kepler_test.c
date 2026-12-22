/*
 * SPDX-License-Identifier: MIT-0
 * kepler_test.c: the Pixel 10's GNSS protocol against a made-up chip (sim_chip.h): the transport with packets lost,
 * spoiled and repeated, the service found and opened, the session through a chip that starts over, and what becomes of a
 * navigation message, above all of one that is no fix. Run by kepler-test.sh.
 */
#include "session.h"
#include "sim_chip.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __func__, __LINE__, #c); exit(1); } } while (0)
#define NEAR(a, b) (fabs((a) - (b)) < 1e-6)

static struct sim_chip chip;
static struct kepler k;
static uint64_t ms;
static unsigned fixes, lines, seed = 1;
static struct gw_fix last;
static char said[200];
static bool noise, hold;                /* rubbish around each packet; the chip's bytes kept for later */
static uint8_t held[40000];
static size_t held_n;
static uint8_t mail[40000];             /* from the chip to the host, delivered once the host is done talking */
static size_t mail_n;

static void
to_host(const uint8_t *b, size_t n)
{
	if (hold) { memcpy(held + held_n, b, n); held_n += n; return; }
	if (noise) { memcpy(mail + mail_n, "\0\0h\0\0h", 6); mail_n += 6; }
	memcpy(mail + mail_n, b, n);
	mail_n += n;
}

/* in pieces of odd sizes, as they come off a pipe */
static void
deliver(void)
{
	while (mail_n != 0) {
		size_t n = 1 + (seed = seed * 1103515245 + 12345) / 65536 % 90;
		uint8_t b[90];

		if (n > mail_n) n = mail_n;
		memcpy(b, mail, n);
		memmove(mail, mail + n, mail_n -= n);
		kepler_bytes(&k, b, n);
	}
}

static void wire(void *ctx, const uint8_t *b, size_t n) { CHECK(ctx == &chip); sim_take(&chip, b, n); }
static void fix(void *ctx, const struct gw_fix *f) { (void)ctx; fixes++; last = *f; }
static void log_line(void *ctx, const char *l) { (void)ctx; lines++; snprintf(said, sizeof(said), "%s", l); }
static uint64_t now_ns(void *ctx) { (void)ctx; return ms * 1000000; }
static const struct kepler_ops ops = { wire, fix, log_line, now_ns };

static void
pass(unsigned for_ms)
{
	deliver();
	for (unsigned t = 0; t < for_ms; t += 50) {
		ms += 50;
		kepler_tick(&k);
		if (ms % 500 == 0) sim_again(&chip);
		deliver();
	}
}

static void
fresh(void)
{
	memset(&chip, 0, sizeof(chip));
	chip.to_host = to_host;
	fixes = lines = 0;
	mail_n = held_n = 0;
	noise = hold = false;
	ms += 100000;
	kepler_begin(&k, &ops, &chip);
}

static void
ready(void)
{
	fresh();
	kepler_search(&k, true);
	pass(200);
	CHECK(k.state == KEPLER_READY && chip.period_ms == 1000);
}

/* ---- the transport and the session -------------------------------------------------------------------------------- */

static void
test_open(void)
{
	fresh();
	pass(100);
	CHECK(k.state == KEPLER_READY && k.handle == 0x11);
	CHECK(chip.resets == 1 && chip.discoveries == 1 && chip.opens == 1 && chip.nacks == 0 && chip.repeats == 0);
	CHECK(chip.pos == 0 && chip.qos == 0);  /* nobody wants positions yet */
	kepler_search(&k, true);
	pass(100);
	CHECK(chip.qos == 1 && chip.pos == 1 && chip.period_ms == 1000);
	CHECK(memcmp(chip.order, "\3\4", 2) == 0);
	CHECK(memcmp(chip.pos_req, "\xe8\3\0\0\0\xff\xff\xff\xff\x0a\0\0\0", 13) == 0);
	CHECK(memcmp(chip.qos_req, "\0\0\0\0\0\0\0\0\0\0\1", 11) == 0);
	kepler_search(&k, true);
	pass(3000);
	CHECK(chip.pos == 1);                   /* asked once */
	kepler_search(&k, false);
	pass(100);
	CHECK(chip.pos == 2 && chip.period_ms == 0 && memcmp(chip.order, "\3\4\4\3", 4) == 0);
	CHECK(memcmp(chip.pos_req, "\0\0\0\0\0\0\0\0\0\x0a\0\0\0", 13) == 0);
	CHECK(memcmp(chip.qos_req, "\0\0\0\0\0\0\0\0\0\1\0", 11) == 0);
	CHECK(chip.repeats == 0 && k.chpp.seen.resent == 0 && chip.resets == 1);
}

static void
test_losses(void)
{
	/* each packet of the opening lost once, in both directions, and spoiled once */
	for (unsigned what = 0; what < 4; what++)
		for (unsigned at = 0; at < 6; at++) {
			memset(&chip, 0, sizeof(chip));
			chip.to_host = to_host;
			mail_n = 0;
			noise = at & 1;
			chip.after_in = chip.after_out = at;
			chip.lose_in = what == 0;
			chip.lose_out = what == 1;
			chip.spoil_out = what == 2;
			chip.lose_ack = what == 3;
			kepler_begin(&k, &ops, &chip);
			kepler_search(&k, true);
			pass(4000);
			CHECK(chip.period_ms == 1000 && k.state == KEPLER_READY && chip.opens == 1);
			CHECK(k.state == KEPLER_READY);
		}
	/* a question lost: sent again after half a second, not before, with the same number */
	ready();
	chip.lose_in = 1;
	kepler_search(&k, false);
	pass(400);
	CHECK(chip.period_ms == 1000);
	pass(200);
	CHECK(chip.period_ms == 0 && k.chpp.seen.resent == 1);
	/* an acknowledgement of something never sent does not count as one */
	ready();
	chip.lose_in = 1;
	kepler_search(&k, false);
	chip.expected += 5;
	sim_packet(&chip, 0, 0, chip.seq, NULL, 0);
	chip.expected -= 5;
	pass(700);
	CHECK(chip.period_ms == 0 && chip.pos == 2);
	/* the answer to it lost: the chip gets it twice and takes it once */
	ready();
	chip.lose_ack = true;
	kepler_search(&k, false);
	pass(700);
	CHECK(chip.pos == 2 && chip.repeats == 1 && chip.period_ms == 0);
	/* everything lost from now on: after five tries a reset, after three of those the end */
	ready();
	chip.lose_in = 1000;
	kepler_search(&k, false);
	pass(2400);
	CHECK(k.chpp.seen.resets_asked == 1 && k.chpp.state == CHPP_UP);
	pass(300);
	CHECK(k.chpp.seen.resets_asked == 2 && k.chpp.state == CHPP_RESETTING && k.state == KEPLER_READY);
	pass(5500);
	CHECK(k.state == KEPLER_READY);
	pass(2500);
	CHECK(k.state == KEPLER_FAILED && k.chpp.state == CHPP_DEAD);
	CHECK(strcmp(said, "the chip does not answer") == 0);
}

static void
test_from_chip(void)
{
	uint8_t b[200], d[4000], big[4000];
	size_t n;
	unsigned acks;

	/* a spoiled packet: a complaint, the packet again, one fix */
	ready();
	chip.spoil_out = 1;
	sim_navigate(&chip, &sim_good);
	pass(0);
	CHECK(fixes == 0 && chip.nacks == 1 && k.chpp.seen.bad_sum == 1);
	chip.seq--;
	sim_navigate(&chip, &sim_good);
	pass(0);
	CHECK(fixes == 1);
	/* the same packet twice: taken once, acknowledged twice */
	acks = chip.acks;
	chip.seq--;
	sim_navigate(&chip, &sim_good);
	pass(0);
	CHECK(fixes == 1 && chip.acks == acks + 1 && chip.nacks == 1);
	/* one left out: the next is refused */
	chip.seq++;
	sim_navigate(&chip, &sim_good);
	pass(0);
	CHECK(fixes == 1 && chip.nacks == 2);
	chip.seq -= 2;
	sim_navigate(&chip, &sim_good);
	pass(0);
	CHECK(fixes == 2);
	/* a datagram over three packets */
	n = sim_notice(d, &(struct sim_part){ 1, b, sim_nav_bytes(&sim_good, b) }, 1);
	sim_packet(&chip, 1, 0, chip.seq++, d, 50);
	pass(0);
	sim_packet(&chip, 1, 0, chip.seq++, d + 50, 60);
	pass(0);
	CHECK(fixes == 2);
	sim_packet(&chip, 0, 0, chip.seq++, d + 110, n - 110);
	pass(0);
	CHECK(fixes == 3);
	/* one that never ends is let go of, and never written past the buffer */
	memset(big, 1, sizeof(big));
	for (int i = 0; i < 4; i++) { sim_packet(&chip, 1, 0, chip.seq++, big, sizeof(big)); pass(0); }
	CHECK(k.chpp.seen.too_long >= 1);
	/* a packet cut off half-way: what follows a second later is read from its start */
	ready();
	hold = true;
	sim_navigate(&chip, &sim_good);
	hold = false;
	chip.kept_n = 0;
	kepler_bytes(&k, held, 40);
	pass(1100);
	chip.seq--;
	sim_navigate(&chip, &sim_good);
	pass(0);
	CHECK(fixes == 1);
	/* the chip asks: which services are here (none), and something else (no) */
	sim_say(&chip, (uint8_t[]){ 0x0f, 0, 9, 0, 0, 0 }, 6);
	pass(0);
	CHECK(chip.host_answers == 1 && chip.last_host_error == 0);
	sim_say(&chip, (uint8_t[]){ 0x02, 0, 9, 0, 1, 0 }, 6);
	pass(0);
	CHECK(chip.host_answers == 2 && chip.last_host_error == 5);
	/* too short to be anything, and another service's handle */
	sim_say(&chip, (uint8_t[]){ 0x11, 3, 0 }, 3);
	pass(0);
	n = sim_notice(d, &(struct sim_part){ 1, b, sim_nav_bytes(&sim_good, b) }, 1);
	d[0] = 0x10;
	sim_say(&chip, d, n);
	pass(0);
	CHECK(fixes == 1 && k.state == KEPLER_READY);
}

static void
test_restart(void)
{
	/* the chip starts over in the middle of a search: found, opened and asked again without a word from the owner */
	ready();
	sim_navigate(&chip, &sim_good);
	pass(0);
	sim_reset(&chip);
	pass(100);
	CHECK(chip.reset_acks == 1 && chip.resets == 1);
	CHECK(chip.discoveries == 2 && chip.opens == 2 && chip.pos == 2 && chip.period_ms == 1000);
	CHECK(k.state == KEPLER_READY);
	sim_navigate(&chip, &sim_good);
	pass(0);
	CHECK(fixes == 2);
	/* and with nobody wanting positions: open again, not searching */
	kepler_search(&k, false);
	pass(100);
	sim_reset(&chip);
	pass(100);
	CHECK(k.state == KEPLER_READY && chip.period_ms == 0 && chip.pos == 3);
	/* both ask at once */
	fresh();
	mail_n = 0;
	sim_reset(&chip);
	pass(1000);
	CHECK(k.state == KEPLER_READY);
}

static void
test_refusals(void)
{
	fresh(); chip.no_service = true; pass(500);
	CHECK(k.state == KEPLER_FAILED && strstr(said, "does not offer"));
	fresh(); chip.refuse_open = true; pass(500);
	CHECK(k.state == KEPLER_FAILED && strstr(said, "refuses"));
	fresh(); chip.mute = true; pass(5500);
	CHECK(k.state == KEPLER_FINDING && chip.discoveries == 3);
	pass(1000);
	CHECK(k.state == KEPLER_FAILED && strstr(said, "no answer") && chip.discoveries == 3);
	fresh(); lines = 0; chip.dead = true; mail_n = 0; kepler_begin(&k, &ops, &chip); pass(7000);
	CHECK(k.state == KEPLER_LINKING);
	pass(1000);
	CHECK(k.state == KEPLER_FAILED && k.chpp.seen.resets_asked == 3 && lines == 1);
	CHECK(!chpp_send(&k.chpp, (uint8_t[]){ 1 }, 1));
	/* an answer to another question changes nothing */
	fresh(); chip.mute = true; pass(100);
	sim_say(&chip, (uint8_t[]){ 0x0f, 1, 77, 0, 0, 0 }, 6);
	pass(100);
	CHECK(k.state == KEPLER_FINDING);
	/* the queue is finite */
	ready();
	chip.lose_in = 100;
	for (int i = 0; i < CHPP_QUEUE; i++) CHECK(chpp_send(&k.chpp, (uint8_t[]){ 1 }, 1));
	CHECK(!chpp_send(&k.chpp, (uint8_t[]){ 1 }, 1));
	static uint8_t big[CHPP_TX_MAX + 1];
	ready();
	CHECK(!chpp_send(&k.chpp, big, sizeof(big)) && !chpp_send(&k.chpp, big, 0));
}

/* ---- the messages ------------------------------------------------------------------------------------------------- */

static unsigned taken;
static void take(void *ctx, const struct betp_msg *m) { (void)ctx; (void)m; taken++; }

static void
test_chain(void)
{
	uint8_t nav[200], sats[200], d[800];
	size_t nn = sim_nav_bytes(&sim_good, nav), n;
	struct sim_part parts[3] = { { 1, nav, nn }, { 16, sats, sim_sats_bytes(1, 12, 431, sats) }, { 99, nav, 5 } };

	ready();
	n = sim_notice(d, parts, 3);
	sim_say(&chip, d, n);
	pass(0);
	CHECK(fixes == 1 && k.n.messages == 1 && k.n.in_view == 12 && NEAR(k.n.best_cn0, 43.1) && k.n.used == 9);
	sim_sats_bytes(2, 5, 300, sats);
	sim_say(&chip, d, sim_notice(d, parts + 1, 1));
	pass(0);
	CHECK(k.n.in_view == 17 && NEAR(k.n.best_cn0, 43.1));
	n = sim_notice(d, parts, 3) - 6;
	/* any chain cut short, and one with a byte too many: nothing of it is taken */
	for (size_t i = 0; i < n; i++) {
		uint8_t *b = malloc(i);         /* its exact size, so a read past the end is seen */

		memcpy(b, d + 6, i);
		taken = 0;
		CHECK(betp_read(b, i, take, NULL) == -1 && taken == 0);
		free(b);
	}
	d[6 + n] = 0;
	CHECK(betp_read(d + 6, n + 1, take, NULL) == -1 && betp_read(d + 6, n, take, NULL) == 3 && taken == 3);
	/* rubbish: no crash, no read past the end */
	for (int r = 0; r < 20000; r++) {
		size_t len = rand() % 120;
		uint8_t *b = malloc(len);

		for (size_t i = 0; i < len; i++) b[i] = rand() % 5 ? rand() % 32 : rand();
		(void)betp_read(b, len, take, NULL);
		(void)betp_handle(b, len);
		free(b);
	}
	CHECK(betp_write(d, 30, 0x11, &(struct betp_msg){ 1, 2, 3, nav, 5 }) == 0);
}

static enum osp_nav
nav(struct sim_nav v, struct gw_fix *f)
{
	uint8_t b[200];
	unsigned used;
	size_t n = sim_nav_bytes(&v, b);

	return osp_nav_fix(b, n, 77, f, &used);
}

static void
test_nav(void)
{
	struct gw_fix f;
	struct sim_nav v = sim_good;
	uint8_t b[200];
	unsigned used;

	CHECK(nav(v, &f) == OSP_FIX);
	CHECK(NEAR(f.lat, 0.5) && NEAR(f.lon, -1.25) && f.received_ns == 77);
	/* 1 482 000 000 s after 6 January 1980 or so: 2026-12-22T12:34:56.5Z is 1797942896.5 s after 1970 */
	CHECK(f.gps_time_ns == (1797942896ull - 315964800ull + 18) * 1000000000ull + 500000000ull && f.leap_seconds == 18);
	CHECK(NEAR(f.hacc_major, 4.2) && NEAR(f.hacc_minor, 4.2));
	CHECK(f.has_alt && NEAR(f.alt_wgs84, 20.5) && NEAR(f.undulation, 18) && NEAR(f.vacc, 7.3) && f.content == GW_CONTENT_3D);
	CHECK(f.reliability == GW_REL_HIGH);
	CHECK(f.has_speed && NEAR(f.speed, 10) && NEAR(f.speed_acc, 1) && f.has_course && NEAR(f.course, 90));
	CHECK(fabs(f.course_acc - 5.7106) < 1e-3);

	/* no fix, and never one made of it */
	memset(&f, 0x55, sizeof(f));
	v = sim_good; v.validity = 1; CHECK(nav(v, &f) == OSP_NO_FIX);
	v = sim_good; v.validity = 0x10000; CHECK(nav(v, &f) == OSP_NO_FIX);
	v = sim_good; v.info = 0; CHECK(nav(v, &f) == OSP_NO_FIX);
	v = sim_good; v.info = 7; CHECK(nav(v, &f) == OSP_NOT_MEASURED);
	v = sim_good; v.info = 1; CHECK(nav(v, &f) == OSP_NOT_MEASURED);
	v = sim_good; v.info = 2; CHECK(nav(v, &f) == OSP_NOT_MEASURED);
	v = sim_good; v.sats = 2; CHECK(nav(v, &f) == OSP_NOT_MEASURED);
	v = sim_good; v.ehpe = 0; CHECK(nav(v, &f) == OSP_NONSENSE);
	v = sim_good; v.lat = v.lon = 0; CHECK(nav(v, &f) == OSP_NONSENSE);
	v = sim_good; v.lat = 900000001; CHECK(nav(v, &f) == OSP_NONSENSE);
	v = sim_good; v.lon = 1800000001; CHECK(nav(v, &f) == OSP_NONSENSE);
	/* a time that does not agree with itself */
	v = sim_good; v.tow_ms += 2000; CHECK(nav(v, &f) == OSP_NONSENSE);
	v = sim_good; v.day++; CHECK(nav(v, &f) == OSP_NONSENSE);
	v = sim_good; v.leap = 0; CHECK(nav(v, &f) == OSP_NONSENSE);
	v = sim_good; v.leap = 16; CHECK(nav(v, &f) == OSP_NONSENSE);
	v = sim_good; v.month = 0; CHECK(nav(v, &f) == OSP_NONSENSE);
	v = sim_good; v.year = 1980; CHECK(nav(v, &f) == OSP_NONSENSE);
	v = sim_good; v.leap = 60; v.tow_ms += 42000; CHECK(nav(v, &f) == OSP_NONSENSE);
	CHECK(((uint8_t *)&f)[0] == 0x55 && ((uint8_t *)&f)[sizeof(f) - 1] == 0x55);
	/* across the end of a week: Saturday 23:59:59.9 UTC is already the next week's 17.9 s */
	v = sim_good; v.day = 26; v.hour = 23; v.minute = 59; v.ms = 59900; v.tow_ms = 17900;
	CHECK(nav(v, &f) == OSP_FIX);
	v.ms = 41900; v.tow_ms = 0;
	CHECK(nav(v, &f) == OSP_FIX);           /* 0.1 s before the week's end, the counter already round */

	/* less of a fix is given as less */
	v = sim_good; v.info = 5; CHECK(nav(v, &f) == OSP_FIX && !f.has_alt && f.content == GW_CONTENT_2D);
	v = sim_good; v.info = 3; CHECK(nav(v, &f) == OSP_FIX && !f.has_alt);
	v = sim_good; v.info = 6; CHECK(nav(v, &f) == OSP_FIX && f.has_alt);
	v = sim_good; v.sats = 3; CHECK(nav(v, &f) == OSP_FIX && !f.has_alt);
	v = sim_good; v.evpe = 0; CHECK(nav(v, &f) == OSP_FIX && !f.has_alt);
	v = sim_good; v.info |= 0x1000; CHECK(nav(v, &f) == OSP_FIX && !f.has_speed && !f.has_course);
	v = sim_good; v.ehve = 0; CHECK(nav(v, &f) == OSP_FIX && !f.has_speed);
	v = sim_good; v.speed = 40; CHECK(nav(v, &f) == OSP_FIX && f.has_speed && !f.has_course);
	v = sim_good; v.course = 36000; CHECK(nav(v, &f) == OSP_FIX && !f.has_course);
	v = sim_good; v.hdop = 0; CHECK(nav(v, &f) == OSP_FIX && f.reliability == GW_REL_LOW);
	v = sim_good; v.hdop = 15; CHECK(nav(v, &f) == OSP_FIX && f.reliability == GW_REL_MEDIUM);
	v = sim_good; v.alt_ellipsoid = -12345; v.alt_sea = -1000; CHECK(nav(v, &f) == OSP_FIX && NEAR(f.alt_wgs84, -123.45));

	/* cut short */
	sim_nav_bytes(&sim_good, b);
	for (size_t i = 0; i < 100; i++) {
		uint8_t *c = malloc(i);

		memcpy(c, b, i);
		CHECK(osp_nav_fix(c, i, 1, &f, &used) == OSP_NONSENSE);
		free(c);
	}
	CHECK(osp_nav_fix(b, 100, 1, &f, &used) == OSP_FIX);
	struct osp_sats s;
	CHECK(!osp_nav_sats(b, 15, &s) && !osp_nav_sats(b, 200 + 8, &s));
}

/* fixes only while they are wanted, and nothing about a place in what is said */
static void
test_wanted(void)
{
	ready();
	struct sim_nav v = sim_good;
	v.validity = 1;
	sim_navigate(&chip, &v);
	pass(0);
	CHECK(fixes == 0 && k.n.nav == 1 && k.n.fixes == 0);
	kepler_search(&k, false);
	sim_navigate(&chip, &sim_good);
	pass(0);
	CHECK(fixes == 0);
	CHECK(lines == 1 && strcmp(said, "the chip's positioning service is open") == 0);
	for (int i = 0; i <= KEPLER_FAILED; i++) CHECK(strcmp(kepler_state_name(i), "?") != 0);
}

int
main(void)
{
	CHECK(chpp_crc32(0, (const uint8_t *)"123456789", 9) == 0xcbf43926u);
	CHECK(chpp_crc32(chpp_crc32(0, (const uint8_t *)"1234", 4), (const uint8_t *)"56789", 5) == 0xcbf43926u);
	test_open();
	test_losses();
	test_from_chip();
	test_restart();
	test_refusals();
	test_chain();
	test_nav();
	test_wanted();
	printf("kepler_test: all passed\n");
	return 0;
}
