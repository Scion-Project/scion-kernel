/*
 * SPDX-License-Identifier: MIT-0
 * scion-gnssd: the phone's GNSS receiver as locationd's GNSS service on iOS 27. It answers the mach service com.apple.gpsd
 * in place of Apple's gpsd (which stays off) and speaks what locationd's legacy XPC client expects (gpsd_wire.h,
 * docs/ios27/GPSD-PROTOCOL.md): a status when locationd connects and every 5 s after, a response to every request, the
 * receiver brought up on START with START_COMPLETED once it searches, STOP_COMPLETED on STOP, and one PVTM a second while
 * the chip reports a fix. This file is the service; the receiver is behind receiver.h, which one by the device that is
 * there: the S9's (receiver_s9.c) or the Pixel 10's (receiver_kepler.c).
 *
 *   scion-gnssd [-f ESW_DIR] [-c CHECKPOINT_S] [-a] [-m] [-P] [-v] [-T]
 *     -f   the ESW pieces (default /private/var/hakios/gnss; the S9 only, as -c and -m)
 *     -c   without a satellite tracked for this long, gnss_stop + gnss_start (default 120)
 *     -m   GLONASS and Galileo besides GPS (gnss_bringup.h; default: the engine's own GPS-only search)
 *     -a   the receiver on from the start and kept on (a test: fixes reach locationd only between its START and STOP;
 *          its EXIT is noted, not obeyed)
 *     -v   one log line per request (its type) and per completion sent
 *     -T   a test without the chip or the sky: made-up fixes at a fixed point (open sea, so never mistaken for a
 *          real one) go through the same NMEA path to locationd, once a second while it wants the receiver on
 *     -P   leave locationd's preferences alone (by default UseLegacyLibXpc is set in com.apple.locationd for mobile,
 *          which makes locationd use the client that talks to com.apple.gpsd; it takes effect at its next start)
 *
 * What it logs (stdout, the launchd job's log) is counts only: requests by type, fixes given, the receiver's stage and
 * satellites. Never a position or a time of day. Assistance locationd offers (time, position, files) is acknowledged
 * and not used yet.
 */
#include "gnss_bringup.h"       /* GB_DEFAULT_DIR */
#include "gpsd_wire.h"
#include "provider.h"
#include "receiver.h"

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

static dispatch_queue_t q;              /* XPC and everything sent to locationd */
static xpc_connection_t client;
static uint64_t started_ns;
static struct receiver_options options = { .esw_dir = GB_DEFAULT_DIR, .checkpoint_s = 120 };
static bool verbose, always_on, test_fixes;

/* asked by locationd (q), done by the receiver's thread */
static atomic_bool want_on;
static atomic_bool quit;                /* EXIT or SIGTERM: leave once the receiver is not in its bring-up */
static atomic_int receiver;             /* enum provider_rx, written by the receiver's thread */
static const char *const rx_names[] = { "off", "starting", "searching", "failed" };

/* counts, for the log */
static unsigned n_req[80], n_req_other, n_bad_req, n_pvtm, n_pvtm_refused, n_connects;

uint64_t
provider_now_ns(void)
{
	static mach_timebase_info_data_t tb;

	if (tb.denom == 0) mach_timebase_info(&tb);
	return mach_continuous_time() * tb.numer / tb.denom;
}

void
provider_say(const char *fmt, ...)
{
	va_list ap;

	printf("scion-gnssd [%7.1f] ", (provider_now_ns() - started_ns) / 1e9);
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
	uint64_t up = (provider_now_ns() - started_ns) / 1000000;
	int rx = atomic_load(&receiver);

	gw_status(&w, provider_now_ns(), up, up, true, rx == RX_STARTING, rx == RX_SEARCHING);
	send_msg("gpsdIndication", &w);
}

static void
send_completed(uint32_t ind, uint32_t req)
{
	struct gw_buf w = { 0 };

	gw_completed(&w, ind, req, provider_now_ns(), GW_RESULT_SUCCESS);
	if (verbose) provider_say("sent %s_COMPLETED", ind == GW_IND_START_COMPLETED ? "START" : "STOP");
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
	if (verbose) provider_say("request %s (%u), transaction %u", gw_request_name(r.type) ? gw_request_name(r.type) : "?", r.type, r.transaction);
	gw_response(&w, r.type, provider_now_ns(), GW_RESULT_SUCCESS);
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
		provider_say("locationd asked us to exit%s", always_on ? " (-a: staying)" : "");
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
		provider_say("client connected (pid %d)", xpc_connection_get_pid(peer));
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
				provider_say("client went away");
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

/* ---- for the receiver (provider.h), on its thread --------------------------------------------------------------- */

bool provider_wants(void) { return always_on || atomic_load(&want_on); }
bool provider_leaving(void) { return atomic_load(&quit); }
enum provider_rx provider_rx(void) { return (enum provider_rx)atomic_load(&receiver); }
const char *provider_rx_name(void) { return rx_names[atomic_load(&receiver)]; }
void provider_note_rx(enum provider_rx rx) { atomic_store(&receiver, rx); }
void provider_sleep(unsigned ms) { usleep((useconds_t)ms * 1000); }

void
provider_set_rx(enum provider_rx rx)
{
	atomic_store(&receiver, rx);
	dispatch_async(q, ^{
		if (rx == RX_SEARCHING && atomic_load(&want_on)) send_completed(GW_IND_START_COMPLETED, GW_REQ_START);
		if (rx == RX_OFF) send_completed(GW_IND_STOP_COMPLETED, GW_REQ_STOP);
		if (client != NULL) send_status();
	});
}

void
provider_fix(const struct gw_fix *f)
{
	struct gw_fix fx = *f;

	dispatch_async(q, ^{
		struct gw_buf w = { 0 };

		if (!atomic_load(&want_on) || client == NULL) return;
		if (gw_pvtm(&w, &fx, provider_now_ns())) { n_pvtm++; send_msg("gpsdIndication", &w); }
		else n_pvtm_refused++;
	});
}

/* the receiver whose device this phone has. The S9's when there is none: its start then says what is missing */
static const struct receiver *
this_phones_receiver(void)
{
	return access(receiver_kepler.node, F_OK) == 0 ? &receiver_kepler : &receiver_s9;
}

static void *
receiver_thread(void *arg)
{
	struct receiver_loop loop = { .r = this_phones_receiver() };

	(void)arg;
	if (test_fixes) {
		receiver_made_up();
	} else {
		if (loop.r->options != NULL) loop.r->options(&options);
		while (receiver_step(&loop)) { }
	}
	exit(0);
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
	provider_say("locationd's UseLegacyLibXpc set: it uses com.apple.gpsd from its next start");
}

static void
log_counts(void)
{
	provider_say("locationd: %u connects; requests START %u STOP %u BUILD_DEVICE %u PING %u EXIT %u, assistance %u, other %u, "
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
		case 'f': options.esw_dir = optarg; break;
		case 'c': options.checkpoint_s = atof(optarg); break;
		case 'a': always_on = true; break;
		case 'm': options.multi = true; break;
		case 'P': pref = false; break;
		case 'v': verbose = true; break;
		case 'T': test_fixes = true; break;
		default:
			fprintf(stderr, "usage: scion-gnssd [-f ESW_DIR] [-c CHECKPOINT_S] [-a] [-m] [-P] [-v] [-T]\n");
			return 2;
		}
	}
	if (options.checkpoint_s < 30) options.checkpoint_s = 30;
	setvbuf(stdout, NULL, _IOLBF, 0);
	started_ns = provider_now_ns();
	if (test_fixes) provider_say("start; TEST: made-up fixes, not the receiver");
	else if (this_phones_receiver() == &receiver_s9) provider_say("start; ESW from %s", options.esw_dir);
	else provider_say("start; the receiver behind %s", this_phones_receiver()->node);
	if (pref) legacy_client_pref();
	q = dispatch_queue_create("scion-gnssd", DISPATCH_QUEUE_SERIAL);
	if (pthread_create(&t, NULL, receiver_thread, NULL) != 0) { provider_say("no thread: %s", strerror(errno)); return 1; }
	dispatch_async(q, ^{ serve(); });
	signal(SIGTERM, SIG_IGN);       /* launchd's stop: the receiver's thread leaves cleanly (the job's ExitTimeOut covers a bring-up) */
	term = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0, q);
	dispatch_source_set_event_handler(term, ^{ atomic_store(&want_on, false); atomic_store(&quit, true); });
	dispatch_resume(term);
	counts = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, q);
	dispatch_source_set_timer(counts, dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_SEC), 60 * NSEC_PER_SEC, NSEC_PER_SEC);
	dispatch_source_set_event_handler(counts, ^{ log_counts(); });
	dispatch_resume(counts);
	dispatch_main();
}
