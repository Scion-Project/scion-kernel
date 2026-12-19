/*
 * SPDX-License-Identifier: MIT-0
 * scion-gnssd: the S9's GNSS receiver as locationd's GNSS service on iOS 27. It answers the mach service com.apple.gpsd
 * in place of Apple's gpsd (which stays off) and speaks what locationd's legacy XPC client expects (gpsd_wire.h,
 * docs/ios27/GPSD-PROTOCOL.md): a status when locationd connects and every 5 s after, a response to every request, the
 * receiver brought up on START (gnss_bringup.h) with START_COMPLETED once it searches, STOP_COMPLETED on STOP, and one
 * PVTM a second while the on-chip engine reports a fix (its NMEA, nmea_fix.h).
 *
 *   scion-gnssd [-f ESW_DIR] [-c CHECKPOINT_S] [-a] [-m] [-P] [-v] [-T]
 *     -f   the ESW pieces (default /private/var/hakios/gnss)
 *     -c   without a satellite tracked for this long, gnss_stop + gnss_start (default 120)
 *     -m   GLONASS and Galileo besides GPS (gnss_bringup.h; default: the engine's own GPS-only search)
 *     -a   the receiver on from the start and kept on (a test: fixes reach locationd only between its START and STOP;
 *          its EXIT is noted, not obeyed)
 *     -v   one log line per request (its type) and per completion sent
 *     -T   a test without the chip or the sky: made-up fixes at TEST_LAT, TEST_LON (open sea, so never mistaken for a
 *          real one) go through the same NMEA path to locationd, once a second while it wants the receiver on
 *     -P   leave locationd's preferences alone (by default UseLegacyLibXpc is set in com.apple.locationd for mobile,
 *          which makes locationd use the client that talks to com.apple.gpsd; it takes effect at its next start)
 *
 * What it logs (stdout, the launchd job's log) is counts only: requests by type, fixes given, the receiver's stage and
 * satellites. Never a position or a time of day. Assistance locationd offers (time, position, files) is acknowledged
 * and not used yet.
 */
#include "gnss_bringup.h"
#include "gnss_report.h"
#include "gpsd_wire.h"
#include "nmea_fix.h"

#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* libxpc: the iPhoneOS SDK has no headers for the listener side; the library is in libSystem */
typedef void *xpc_object_t;
typedef xpc_object_t xpc_connection_t;
typedef const struct _xpc_type_s *xpc_type_t;
typedef void (^xpc_handler_t)(xpc_object_t);
extern const struct _xpc_type_s _xpc_type_connection, _xpc_type_dictionary, _xpc_type_error;
#define XPC_TYPE_CONNECTION (&_xpc_type_connection)
#define XPC_TYPE_DICTIONARY (&_xpc_type_dictionary)
#define XPC_TYPE_ERROR (&_xpc_type_error)
#define XPC_CONNECTION_MACH_SERVICE_LISTENER (1 << 0)
xpc_connection_t xpc_connection_create_mach_service(const char *, dispatch_queue_t, uint64_t);
void xpc_connection_set_event_handler(xpc_connection_t, xpc_handler_t);
void xpc_connection_resume(xpc_connection_t);
void xpc_connection_cancel(xpc_connection_t);
void xpc_connection_send_message(xpc_connection_t, xpc_object_t);
pid_t xpc_connection_get_pid(xpc_connection_t);
xpc_type_t xpc_get_type(xpc_object_t);
xpc_object_t xpc_retain(xpc_object_t);
void xpc_release(xpc_object_t);
xpc_object_t xpc_dictionary_create(const char *const *, const xpc_object_t *, size_t);
const void *xpc_dictionary_get_data(xpc_object_t, const char *, size_t *);
void xpc_dictionary_set_data(xpc_object_t, const char *, const void *, size_t);

#define LEAP_SECONDS 18                 /* GPS - UTC since 2017 */
#define TEST_LAT 0.5                    /* -T's made-up position: the Gulf of Guinea, nowhere a phone is */
#define TEST_LON 0.5

static dispatch_queue_t q;              /* XPC and everything sent to locationd */
static xpc_connection_t client;
static uint64_t started_ns;
static const char *esw_dir = GB_DEFAULT_DIR;
static double checkpoint_s = 120;
static bool multi, verbose, always_on, test_fixes;

/* asked by locationd (q), done by the chip thread */
static atomic_bool want_on;
static atomic_bool quit;                /* EXIT or SIGTERM: leave once the receiver is not in its bring-up */
static atomic_int receiver;             /* enum below, written by the chip thread */
enum { RX_OFF, RX_STARTING, RX_SEARCHING, RX_FAILED };
static const char *const rx_names[] = { "off", "starting", "searching", "failed" };

/* counts, for the log */
static unsigned n_req[80], n_req_other, n_bad_req, n_pvtm, n_pvtm_refused, n_connects;

static uint64_t
now_ns(void)
{
	static mach_timebase_info_data_t tb;

	if (tb.denom == 0) mach_timebase_info(&tb);
	return mach_continuous_time() * tb.numer / tb.denom;
}

static void
say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void
say(const char *fmt, ...)
{
	va_list ap;

	printf("scion-gnssd [%7.1f] ", (now_ns() - started_ns) / 1e9);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}

/* ---- to locationd (on q) ------------------------------------------------------------------------------------- */

static void
send_msg(const char *key, struct gw_buf *w)
{
	if (client != NULL && !w->oom && w->n > 0) {
		xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0);

		xpc_dictionary_set_data(d, key, w->b, w->n);
		xpc_connection_send_message(client, d);
		xpc_release(d);
	}
	gw_free(w);
}

static void
send_status(void)
{
	struct gw_buf w = { 0 };
	uint64_t up = (now_ns() - started_ns) / 1000000;
	int rx = atomic_load(&receiver);

	gw_status(&w, now_ns(), up, up, true, rx == RX_STARTING, rx == RX_SEARCHING);
	send_msg("gpsdIndication", &w);
}

static void
send_completed(uint32_t ind, uint32_t req)
{
	struct gw_buf w = { 0 };

	gw_completed(&w, ind, req, now_ns(), GW_RESULT_SUCCESS);
	if (verbose) say("sent %s_COMPLETED", ind == GW_IND_START_COMPLETED ? "START" : "STOP");
	send_msg("gpsdIndication", &w);
}

static void
handle_request(const uint8_t *b, size_t n)
{
	struct gw_request r;
	struct gw_buf w = { 0 };

	if (!gw_read_request(b, n, &r) || !r.has_type) { n_bad_req++; return; }
	if (r.type < sizeof(n_req) / sizeof(n_req[0])) n_req[r.type]++;
	else n_req_other++;
	if (verbose) say("request %s (%u), transaction %u", gw_request_name(r.type) ? gw_request_name(r.type) : "?", r.type, r.transaction);
	gw_response(&w, r.type, now_ns(), GW_RESULT_SUCCESS);
	send_msg("gpsdResponse", &w);
	switch (r.type) {
	case GW_REQ_BUILD_DEVICE:
	case GW_REQ_PING:
		send_status();
		break;
	case GW_REQ_START:
		atomic_store(&want_on, true);
		if (atomic_load(&receiver) == RX_SEARCHING) send_completed(GW_IND_START_COMPLETED, GW_REQ_START);
		break;
	case GW_REQ_STOP:
		atomic_store(&want_on, false);
		if (always_on || (atomic_load(&receiver) != RX_SEARCHING && atomic_load(&receiver) != RX_STARTING))
			send_completed(GW_IND_STOP_COMPLETED, GW_REQ_STOP);
		break;
	case GW_REQ_EXIT:
		say("locationd asked us to exit%s", always_on ? " (-a: staying)" : "");
		atomic_store(&want_on, false);
		if (!always_on) atomic_store(&quit, true);
		break;
	default:
		break;          /* assistance, configuration: acknowledged, not used */
	}
}

static void
serve(void)
{
	xpc_connection_t l = xpc_connection_create_mach_service("com.apple.gpsd", q, XPC_CONNECTION_MACH_SERVICE_LISTENER);
	static dispatch_source_t alive;

	xpc_connection_set_event_handler(l, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
		n_connects++;
		say("client connected (pid %d)", xpc_connection_get_pid(peer));
		if (client != NULL) {
			xpc_connection_cancel(client);
			xpc_release(client);
		}
		client = xpc_retain(peer);
		send_status();
		xpc_connection_set_event_handler(peer, ^(xpc_object_t m) {
			if (xpc_get_type(m) == XPC_TYPE_DICTIONARY) {
				size_t len = 0;
				const void *req = xpc_dictionary_get_data(m, "gpsdRequest", &len);

				if (req != NULL) handle_request(req, len);
			} else if (xpc_get_type(m) == XPC_TYPE_ERROR && peer == client) {
				say("client went away");
				xpc_release(client);
				client = NULL;
				atomic_store(&want_on, false);
			}
		});
		xpc_connection_resume(peer);
	});
	xpc_connection_resume(l);
	alive = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, q);
	dispatch_source_set_timer(alive, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), 5 * NSEC_PER_SEC, NSEC_PER_SEC);
	dispatch_source_set_event_handler(alive, ^{ if (client != NULL) send_status(); });
	dispatch_resume(alive);
}

/* ---- the receiver (the chip thread owns the device) ------------------------------------------------------------ */

static struct gr_state rep;
static struct nf_state nf;

/* one NMEA sentence from the engine; a closed epoch with a fix goes to locationd */
static void
take_sentence(const char *s)
{
	struct nf_epoch e;
	struct gw_fix f;

	(void)gr_nmea(&rep, s);
	if (nf_feed(&nf, s, &e) != 1) return;
	if (!nf_to_fix(&e, LEAP_SECONDS, now_ns(), &f)) return;
	dispatch_async(q, ^{
		struct gw_buf w = { 0 };
		struct gw_fix fx = f;

		if (!atomic_load(&want_on) || client == NULL) return;
		if (gw_pvtm(&w, &fx, now_ns())) { n_pvtm++; send_msg("gpsdIndication", &w); }
		else n_pvtm_refused++;
	});
}

static void
on_text(const char *line, void *ctx)
{
	char s[200];

	(void)ctx;
	if (gr_onchip_sentence(line, s, sizeof(s))) take_sentence(s);
	else (void)gr_chunk(&rep, line);
}

static void
on_log(const char *line, void *ctx)
{
	(void)ctx;
	say("chip: %s", line);          /* gnss_chip's own messages: steps, ids, counts */
}

static void
set_rx(int rx)
{
	atomic_store(&receiver, rx);
	dispatch_async(q, ^{
		if (rx == RX_SEARCHING && atomic_load(&want_on)) send_completed(GW_IND_START_COMPLETED, GW_REQ_START);
		if (rx == RX_OFF) send_completed(GW_IND_STOP_COMPLETED, GW_REQ_STOP);
		if (client != NULL) send_status();
	});
}

static void *
chip_thread(void *arg)
{
	struct gc_events ev = { .text = on_text, .log = on_log };
	static struct gb_esw esw;
	bool open = false, powered = false;
	double since_cp = 0, retry = 0, since_log = 0;

	(void)arg;
	for (;;) {
		bool want = always_on || atomic_load(&want_on);
		int rx = atomic_load(&receiver);

		/* never in the middle of the bring-up (it runs to its end in this thread): a hub left half-way stops answering */
		if (atomic_load(&quit)) {
			if (rx == RX_SEARCHING) { (void)gb_search_stop(); gc_poll(2); }
			if (open) gc_close();
			say("exit (%u epochs, %u with a fix)", nf.epochs, nf.fixes);
			exit(0);
		}

		if (want && rx != RX_SEARCHING && retry <= 0) {
			const char *failed = NULL;

			set_rx(RX_STARTING);
			if (!open && gc_open(&ev) != 0) failed = "open /dev/hakios-gnss";
			else open = true;
			if (failed == NULL && !powered) {
				if (gb_find_esw(esw_dir, &esw) < 0) failed = "no ESW";
				else if ((failed = gb_power_on(&esw)) == NULL) powered = true;
			}
			if (failed == NULL && gb_search_start(multi) != 0) failed = "gnss_start";
			if (failed != NULL) {
				say("receiver: %s failed; again in 30 s", failed);
				if (open) gc_close();
				open = powered = false;
				retry = 30;
				atomic_store(&receiver, RX_FAILED);
			} else {
				gr_reset(&rep);
				nf_reset(&nf);
				since_cp = 0;
				say("receiver: searching");
				set_rx(RX_SEARCHING);
			}
			continue;
		}
		if (!want && rx == RX_SEARCHING) {
			(void)gb_search_stop();
			gc_poll(2);
			say("receiver: stopped (%u epochs, %u with a fix)", nf.epochs, nf.fixes);
			set_rx(RX_OFF);
			continue;
		}
		if (!want && rx == RX_FAILED) { atomic_store(&receiver, RX_OFF); retry = 0; }
		if (!open) { usleep(200000); retry -= 0.2; continue; }
		if (gc_poll(0.5) < 0) {
			say("receiver: the device failed");
			gc_close();
			open = powered = false;
			if (atomic_load(&receiver) == RX_SEARCHING) atomic_store(&receiver, RX_FAILED);
			retry = 5;
			continue;
		}
		retry -= 0.5;
		since_cp += 0.5;
		since_log += 0.5;
		if (atomic_load(&receiver) == RX_SEARCHING && gr_stage(&rep) < 3 && since_cp >= checkpoint_s) {
			(void)gb_search_stop();          /* nothing tracked: restart the search (it prints its table) */
			gc_poll(5);
			(void)gb_search_start(multi);
			since_cp = 0;
		}
		if (since_log >= 60) {
			since_log = 0;
			say("receiver %s: stage %d, GPS det %u/%u PR %u, GLO %u/%u, GAL %u/%u, BDS %u/%u, NMEA %u (bad %u), "
			    "epochs %u, fixes %u, used %d, HDOP %.1f, best C/N0 %d", rx_names[atomic_load(&receiver)],
			    gr_stage(&rep), rep.det[GR_GPS], rep.att[GR_GPS], rep.valid_pr[GR_GPS], rep.det[GR_GLO],
			    rep.att[GR_GLO], rep.det[GR_GAL], rep.att[GR_GAL], rep.det[GR_BDS], rep.att[GR_BDS], rep.sentences,
			    rep.bad_checksum, nf.epochs, nf.fixes, rep.sats_used, rep.hdop, rep.best_cn0);
		}
	}
	return NULL;
}

/* -T: the chip thread's part played with made-up epochs, one a second */
static void *
test_thread(void *arg)
{
	unsigned since_log = 0;

	(void)arg;
	for (;;) {
		bool want = always_on || atomic_load(&want_on);
		int rx = atomic_load(&receiver);
		struct timespec ts;

		if (atomic_load(&quit)) { say("exit (test: %u epochs, %u with a fix)", nf.epochs, nf.fixes); exit(0); }
		clock_gettime(CLOCK_REALTIME, &ts);
		if (want && rx != RX_SEARCHING) {
			gr_reset(&rep);
			nf_reset(&nf);
			say("receiver (test): made-up fixes at the test point");
			set_rx(RX_SEARCHING);
		} else if (!want && rx == RX_SEARCHING) {
			say("receiver (test): stopped (%u epochs, %u with a fix)", nf.epochs, nf.fixes);
			set_rx(RX_OFF);
		} else if (rx == RX_SEARCHING) {
			char buf[400], *line, *save;

			if (nf_test_epoch((int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000, TEST_LAT, TEST_LON, buf, sizeof(buf)) > 0)
				for (line = strtok_r(buf, "\r\n", &save); line != NULL; line = strtok_r(NULL, "\r\n", &save))
					take_sentence(line);
		}
		if (++since_log >= 60) {
			since_log = 0;
			say("receiver %s (test): epochs %u, fixes %u", rx_names[atomic_load(&receiver)], nf.epochs, nf.fixes);
		}
		usleep((useconds_t)(1000000 - ts.tv_nsec / 1000));
	}
	return NULL;
}

/* ---- main ---------------------------------------------------------------------------------------------------- */

static void
legacy_client_pref(void)
{
	CFStringRef key = CFSTR("UseLegacyLibXpc"), dom = CFSTR("com.apple.locationd"), user = CFSTR("mobile");
	CFPropertyListRef v = CFPreferencesCopyValue(key, dom, user, kCFPreferencesAnyHost);

	if (v != NULL && CFEqual(v, kCFBooleanTrue)) { CFRelease(v); return; }
	if (v != NULL) CFRelease(v);
	CFPreferencesSetValue(key, kCFBooleanTrue, dom, user, kCFPreferencesAnyHost);
	CFPreferencesSynchronize(dom, user, kCFPreferencesAnyHost);
	say("locationd's UseLegacyLibXpc set: it uses com.apple.gpsd from its next start");
}

static void
log_counts(void)
{
	say("locationd: %u connects; requests START %u STOP %u BUILD_DEVICE %u PING %u EXIT %u, assistance %u, other %u, "
	    "unreadable %u; PVTM sent %u, refused %u", n_connects, n_req[GW_REQ_START], n_req[GW_REQ_STOP],
	    n_req[GW_REQ_BUILD_DEVICE], n_req[GW_REQ_PING], n_req[GW_REQ_EXIT],
	    n_req[GW_REQ_INJECT_ASSISTANCE_POSITION] + n_req[GW_REQ_INJECT_ASSISTANCE_TIME] +
	    n_req[GW_REQ_INJECT_ASSISTANCE_FILE] + n_req[GW_REQ_INJECT_RTI_FILE], n_req_other, n_bad_req, n_pvtm,
	    n_pvtm_refused);
}

int
main(int argc, char **argv)
{
	bool pref = true;
	pthread_t t;
	int c;
	static dispatch_source_t counts, term;

	while ((c = getopt(argc, argv, "f:c:amPvT")) != -1) {
		switch (c) {
		case 'f': esw_dir = optarg; break;
		case 'c': checkpoint_s = atof(optarg); break;
		case 'a': always_on = true; break;
		case 'm': multi = true; break;
		case 'P': pref = false; break;
		case 'v': verbose = true; break;
		case 'T': test_fixes = true; break;
		default:
			fprintf(stderr, "usage: scion-gnssd [-f ESW_DIR] [-c CHECKPOINT_S] [-a] [-m] [-P] [-v] [-T]\n");
			return 2;
		}
	}
	if (checkpoint_s < 30) checkpoint_s = 30;
	setvbuf(stdout, NULL, _IOLBF, 0);
	started_ns = now_ns();
	if (test_fixes) say("start; TEST: made-up fixes, not the receiver");
	else say("start; ESW from %s", esw_dir);
	if (pref) legacy_client_pref();
	q = dispatch_queue_create("scion-gnssd", DISPATCH_QUEUE_SERIAL);
	if (pthread_create(&t, NULL, test_fixes ? test_thread : chip_thread, NULL) != 0) { say("no thread: %s", strerror(errno)); return 1; }
	dispatch_async(q, ^{ serve(); });
	signal(SIGTERM, SIG_IGN);       /* launchd's stop: the chip thread leaves cleanly (the job's ExitTimeOut covers a bring-up) */
	term = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0, q);
	dispatch_source_set_event_handler(term, ^{ atomic_store(&want_on, false); atomic_store(&quit, true); });
	dispatch_resume(term);
	counts = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, q);
	dispatch_source_set_timer(counts, dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_SEC), 60 * NSEC_PER_SEC, NSEC_PER_SEC);
	dispatch_source_set_event_handler(counts, ^{ log_counts(); });
	dispatch_resume(counts);
	dispatch_main();
}
