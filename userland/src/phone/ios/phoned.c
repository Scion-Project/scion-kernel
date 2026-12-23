/* SPDX-License-Identifier: MIT-0 */
/*
 * scion-phoned: the phone's calls and texts between its modem and iOS's programs (docs/pixel10-cellular.md). What it does is in
 * phone_service.c, phone_loop.c and the modem's back end (sit_client.h); here is what is iOS's own: the files, who may talk to it,
 * the clocks, the log. A job of launchd's (com.scion.phoned), as root.
 *
 *   scion-phoned                 the daemon. Without its configuration, or in a boot whose kernel has no /dev/scion-modem, it exits 0
 *                                and launchd leaves it
 *   scion-phoned state           what the modem says of itself, the SIM and the network
 *   scion-phoned pin             asks for the SIM's PIN here, without showing it
 *   scion-phoned radio on|off
 *
 * THE LOG (/private/var/log/scion-phoned.log) has no number, no text, no PIN and nothing that names a card or a person.
 */
#include <errno.h>
#include <fcntl.h>
#include <mach/message.h>
#include <notify.h>
#include <readpassphrase.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include "../phone_loop.h"
#include "../phone_store.h"
#include "../sit_client.h"
#include "phone_ask.h"
#include "phone_ios.h"

#define CONFIG  "/private/var/local/scion-phone.conf"
#define DEVICE  "/dev/scion-modem"
#define DEVICE_SECONDS  30
#define TEXTS   "/private/var/db/scion-phoned"
#define LOG     "/private/var/log/scion-phoned.log"

/* libproc's, without a header in the SDK: the file of the program with this token, which cannot be another's by then */
extern int proc_pidpath_audittoken(audit_token_t *token, void *path, uint32_t size);

static struct phone_loop loop;
static struct phone_service service;
static struct phone_store store;
static struct sit_client modem;

void
phone_ask_log(const char *line)
{
	time_t t = time(NULL);
	struct tm tm;
	struct stat st;
	FILE *f;

	gmtime_r(&t, &tm);
	if (stat(LOG, &st) == 0 && st.st_size > 256 * 1024) {
		(void)rename(LOG, LOG ".old");
	}
	if ((f = fopen(LOG, "a")) != NULL) {
		fprintf(f, "%04d-%02d-%02dT%02d:%02d:%02dZ %s\n", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min,
		    tm.tm_sec, line);
		fclose(f);
	}
}

static uint64_t
now(void)
{
	return clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW) / 1000000u;         /* (goes on while the phone sleeps) */
}

static int64_t
wall(void)
{
	return time(NULL);
}

static uint8_t
may(int fd)
{
	static const struct {
		const char *path;
		uint8_t may;
	} program[] = {
		{ "/System/Library/PrivateFrameworks/TelephonyUtilities.framework/callservicesd", PHONE_FOR_CALLS },
		{ "/System/Library/PrivateFrameworks/IMCore.framework/imagent.app/imagent", PHONE_FOR_TEXTS },
	};
	audit_token_t token;
	socklen_t n = sizeof(token);
	char path[1024] = "", line[1100];
	uid_t uid;
	gid_t gid;

	if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERTOKEN, &token, &n) == 0 && proc_pidpath_audittoken(&token, path, sizeof(path)) > 0) {
		for (size_t i = 0; i < sizeof(program) / sizeof(program[0]); i++) {
			if (strcmp(path, program[i].path) == 0) {
				return program[i].may;
			}
		}
	}
	if (getpeereid(fd, &uid, &gid) == 0 && uid == 0) {
		return PHONE_FOR_TOOL;
	}
	snprintf(line, sizeof(line), "%s wants to talk to the modem and may not", path[0] != 0 ? path : "a program");
	phone_ask_log(line);
	return 0;
}

static void
typed(struct phone_loop *l)
{
	char pin[16];

	if (phone_ask_pin(pin)) {
		enum phone_result r = phone_service_pin(l->service, pin, l->now());

		if (r == PHONE_BAD) {
			phone_ask(PHONE_SAY_PIN, l->back->state(l->b)->pin_tries);      /* (not four to eight digits: no try spent) */
		}
	}
	memset_s(pin, sizeof(pin), 0, sizeof(pin));
}

static bool host_write(void *a, const uint8_t *m, uint32_t n) { (void)a; return phone_loop_write(&loop, m, n); }
static void host_line(void *a, uint32_t client, const char *line) { (void)a; phone_loop_line(&loop, client, line); }
static uint32_t host_keep(void *a, const uint8_t *pdu, uint32_t n) { (void)a; return phone_store_put(&store, pdu, n); }
static void host_forget(void *a, uint32_t id) { (void)a; (void)phone_store_drop(&store, id); }
static void host_notice(void *a, enum phone_notice what, int tries) { (void)a; phone_ask(what, tries); }
static void host_log(void *a, const char *line) { (void)a; phone_ask_log(line); }

static bool
configuration(struct sit_config *c)
{
	FILE *f = fopen(CONFIG, "r");
	char line[256];

	sit_config_none(c);
	if (f == NULL) {
		return false;
	}
	while (fgets(line, sizeof(line), f) != NULL) {
		line[strcspn(line, "\r\n")] = 0;
		if (line[0] != 0 && line[0] != '#' && !sit_config_line(c, line)) {
			phone_ask_log("a line of " CONFIG " is not understood, and left out");
		}
	}
	fclose(f);
	return true;
}

/* how many calls there are, for the audio driver's side and the screen's (phone_ios.h) */
static void
tell_calls(void)
{
	static int token = -1;
	static uint64_t was = ~0ull;
	const struct phone_call *c;
	uint64_t talks = 0;

	for (unsigned i = 0; (c = sit_backend.call(&modem, i)) != NULL; i++) {
		talks |= c->state == PHONE_CALL_ACTIVE ? PHONE_NOTE_TALKS : 0;
		talks |= c->state == PHONE_CALL_ALERTING || c->state == PHONE_CALL_DIALING ? PHONE_NOTE_RINGS_THERE : 0;
	}
	if (talks != was && (token != -1 || notify_register_check(PHONE_NOTE_CALLS, &token) == NOTIFY_STATUS_OK)) {
		was = talks;
		notify_set_state(token, talks);
		notify_post(PHONE_NOTE_CALLS);
	}
}

static int
daemon_main(void)
{
	static const struct phone_service_host host = { .write = host_write, .line = host_line, .keep = host_keep, .forget = host_forget,
		.notice = host_notice, .log = host_log };
	struct sit_config cfg;
	struct phone_host up;
	uint8_t pdu[PHONE_TPDU + 13];
	uint32_t n = sizeof(pdu), id = 0;
	int64_t arrived;
	int fd, door, bell[2];

	if (!configuration(&cfg)) {
		return 0;
	}
	/* (the kernel makes it a few seconds after its start, perhaps after this program's) */
	for (uint32_t i = 0; (fd = open(DEVICE, O_RDWR | O_NONBLOCK | O_CLOEXEC)) < 0 && errno == ENOENT && i < DEVICE_SECONDS; i++) {
		sleep(1);
	}
	if (fd < 0) {
		int e = errno;

		phone_ask_log(e == ENOENT || e == ENXIO ? "this boot has no " DEVICE ": nothing to do" : DEVICE " cannot be opened");
		return e == ENOENT || e == ENXIO ? 0 : 1;
	}
	if ((door = phone_loop_door(PHONE_SOCKET)) < 0 || pipe(bell) != 0 || !phone_ask_start(bell[1])) {
		phone_ask_log("the socket, or the thread for the windows, cannot be made");
		return 1;
	}
	signal(SIGPIPE, SIG_IGN);
	phone_service_init(&service, &sit_backend, &modem, &host);
	up = phone_service_host(&service);
	sit_client_init(&modem, &cfg, &up);
	phone_loop_init(&loop, &service, &sit_backend, &modem, fd, door);
	loop.now = now;
	loop.wall = wall;
	loop.may = may;
	loop.woken = typed;
	loop.wake = bell[0];
	phone_service_tick(&service, now(), wall());
	if (!phone_store_open(&store, TEXTS)) {
		phone_ask_log(TEXTS " cannot be used: texts are NOT TAKEN, the network keeps them");
	}
	while ((id = phone_store_next(&store, id, pdu, &n, &arrived)) != 0) {
		phone_service_kept(&service, id, pdu, n, arrived);
		n = sizeof(pdu);
	}
	phone_ask_log("started");
	while (phone_loop_once(&loop)) {
		tell_calls();
	}
	phone_ask_log(DEVICE " is gone");
	return 1;
}

/* ---- the tool ---- */

static void
print_state(const char *line)
{
	static const char *const power[] = { "no modem", "starting", "radio off", "radio on" };
	static const char *const sim[] = { "not known", "none", "cannot be read", "needs its PIN", "needs its PUK", "refused by the network", "ready" };
	static const char *const reg[] = { "none", "looking for one", "refused", "home", "roaming" };
	static const char *const tech[] = { "", "2G", "3G", "LTE", "5G" };
	unsigned v[4], voice, sms, data;
	const char *texts = access(PHONE_BLASTDOOR, F_OK) == 0 ? "possible" :
	    "possible, but Messages CANNOT SHOW what comes (MessagesBlastDoorService is switched off)";
	int bars, dbm, pin, puk;

	if (sscanf(line, "S %u %u %u %u %d %d %d %d %u %u %u", &v[0], &v[1], &v[2], &v[3], &bars, &dbm, &pin, &puk, &voice, &sms, &data) != 11 ||
	    v[0] > 3 || v[1] > 6 || v[2] > 4 || v[3] > 4) {
		printf("%s\n", line);
		return;
	}
	printf("modem:   %s\nSIM:     %s", power[v[0]], sim[v[1]]);
	if (pin >= 0 && (v[1] == PHONE_SIM_PIN || v[1] == PHONE_SIM_PUK)) {
		printf(" (tries left: %d)", v[1] == PHONE_SIM_PIN ? pin : puk);
	}
	printf("\nnetwork: %s %s, %d bars, %d dBm\ncalls:   %s\ntexts:   %s\ndata:    %s\n", reg[v[2]], tech[v[3]], bars, dbm,
	    voice ? "possible (NO EMERGENCY CALLS)" : "not now", sms ? texts : "not now", data ? "up" : "not up");
}

static int
tool(const char *ask, const char *answer)
{
	struct sockaddr_un at = { .sun_family = AF_UNIX, .sun_path = PHONE_SOCKET };
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	char line[512];
	FILE *f;

	if (fd < 0 || connect(fd, (struct sockaddr *)&at, sizeof(at)) != 0 || (f = fdopen(fd, "r+")) == NULL) {
		fprintf(stderr, "scion-phoned: the daemon does not run (" CONFIG ", and a kernel with " DEVICE ")\n");
		return 1;
	}
	dprintf(fd, "H tool\n%s", ask);
	while (fgets(line, sizeof(line), f) != NULL) {
		line[strcspn(line, "\n")] = 0;
		if (answer == NULL && line[0] == 'S') {
			print_state(line);
			return 0;
		}
		if (answer != NULL && strncmp(line, answer, strlen(answer)) == 0) {
			printf("%s\n", line + strlen(answer));
			return strcmp(line + strlen(answer), "ok") != 0;
		}
	}
	fprintf(stderr, "scion-phoned: no answer\n");
	return 1;
}

int
main(int argc, char **argv)
{
	if (argc == 1) {
		return daemon_main();
	}
	if (argc == 2 && strcmp(argv[1], "state") == 0) {
		return tool("", NULL);
	}
	if (argc == 3 && strcmp(argv[1], "radio") == 0 && (strcmp(argv[2], "on") == 0 || strcmp(argv[2], "off") == 0)) {
		return tool(argv[2][1] == 'n' ? "O 1\n" : "O 0\n", "F O ");
	}
	if (argc == 2 && strcmp(argv[1], "pin") == 0) {
		char digits[16], ask[24];
		int r;

		if (readpassphrase("SIM PIN: ", digits, sizeof(digits), RPP_REQUIRE_TTY) == NULL) {
			return 1;
		}
		snprintf(ask, sizeof(ask), "P %s\n", digits);
		r = tool(ask, "F P ");
		memset_s(digits, sizeof(digits), 0, sizeof(digits));
		memset_s(ask, sizeof(ask), 0, sizeof(ask));
		return r;
	}
	fprintf(stderr, "usage: scion-phoned [state | pin | radio on|off]\n");
	return 2;
}
