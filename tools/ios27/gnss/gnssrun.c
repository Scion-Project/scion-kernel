/*
 * SPDX-License-Identifier: MIT-0
 * gnssrun: the S9's GNSS receiver brought up on iOS 27 and watched, from the command line (root, over devsh or a shell).
 * It is the iOS 16.5 line's gnssd chip sequence (userland/src/gnss_chip.c, docs/gnss.md) without the daemon around it:
 *
 *   gnssrun state                      is /dev/hakios-gnss there, and is the hub's GNSS engine answering (nothing loaded)
 *   gnssrun run [-t SECONDS] [-f DIR] [-c S] [-k]
 *        the whole bring-up: the MiniMe's AR table cut (RPC 0x05), the external LNA's pin mux (P17 = 1), the hub's log to the
 *        host, GnssPvtDataStart, the ESW (DIR/gnss-esw-N-ADDR.bin, default /private/var/hakios/gnss) through PASSTHROUGH
 *        and the baseband's boot ROM, RESET, esw_ctrl (retain), CONFIG_SET without EXT_OSC, EXT_LNA, IDLE, ON, then the
 *        on-chip engine's disable_indoor + gnss_start; then it listens for SECONDS (default 600) and prints one status line
 *        every 10 s; every S seconds (default 120) without a satellite, gnss_stop + gnss_start, which makes the engine
 *        print its search table; at the end gnss_stop (-k keeps the receiver on).
 *
 * What it prints is counts only (tools/ios27/gnss/gnss_report.h): engine states, detections/attempts per constellation,
 * valid pseudoranges, AGC, noise, NMEA fix quality, satellites used and in view, the best C/N0, HDOP. Never a position,
 * a time of day or a hub line as it is: nothing it prints can say where the phone is.
 *
 * It gives the chip no time, position or orbit (no assistance): a cold start, which needs open sky for minutes.
 * The device is the kernel's (drivers/input/ssp/hakios.ssp.c, made at shub=6); one program at a time has it.
 * Exit: 0 a fix was seen, 1 none (the last status line says how far it got), 2 usage, 3 the device or a step failed.
 */
#include "gnss_chip.h"
#include "gnss_report.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static struct gr_state st;
static int last_state = -1;
static unsigned asserts;
static volatile sig_atomic_t stop;
static double t0;
static const char *const state_names[] = { "RESET", "SETUP", "OFF", "SLEEP", "IDLE", "ON", "POWER_SAVE", "TEST",
	"SHUTDOWN", "ERROR", "PASSTHROUGH" };
static const char *const stage_names[] = { "nothing heard", "searching, no detection", "detections, no satellite tracked",
	"satellites tracked (valid pseudoranges)", "satellites in view (NMEA)", "FIX" };

static double
mono(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void
on_text(const char *line, void *ctx)
{
	char s[200];

	(void)ctx;
	if (gr_onchip_sentence(line, s, sizeof(s))) (void)gr_nmea(&st, s);
	else (void)gr_chunk(&st, line);
}

static void
on_state(unsigned from, unsigned to, void *ctx)
{
	(void)ctx;
	last_state = (int)to;
	printf("[%6.1f] engine: %s -> %s\n", mono() - t0, from < 11 ? state_names[from] : "?", to < 11 ? state_names[to] : "?");
	fflush(stdout);
}

static void
on_assert(const char *file, unsigned line, void *ctx)
{
	(void)ctx;
	asserts++;
	printf("[%6.1f] the chip asserted: %s line %u\n", mono() - t0, file, line);
	fflush(stdout);
}

static void
on_log(const char *line, void *ctx)
{
	(void)ctx;
	printf("[%6.1f] %s\n", mono() - t0, line);       /* gnss_chip's own messages: steps, ids, counts */
	fflush(stdout);
}

static void
status(void)
{
	int stage = gr_stage(&st);

	printf("[%6.1f] status: %s | GPS det %u/%u PR %u, GLO %u/%u, GAL %u/%u, BDS %u/%u (%u tables) | AGC %s%.1f dB, "
	    "noise %.3f (table %.3f) | NMEA %u (bad %u): fix %d, used %d, HDOP %.1f, %dD, in view GPS %d GLO %d GAL %d "
	    "BDS %d, best C/N0 %d | engine %s, asserts %u\n",
	    mono() - t0, stage_names[stage], st.det[GR_GPS], st.att[GR_GPS], st.valid_pr[GR_GPS], st.det[GR_GLO],
	    st.att[GR_GLO], st.det[GR_GAL], st.att[GR_GAL], st.det[GR_BDS], st.att[GR_BDS], st.tables,
	    st.have_agc ? "" : "-", st.agc_gps_db, st.noise_gps, st.noise_table, st.sentences, st.bad_checksum,
	    st.fix_quality, st.sats_used, st.hdop, st.fix_dim, st.in_view[GR_GPS], st.in_view[GR_GLO], st.in_view[GR_GAL],
	    st.in_view[GR_BDS], st.best_cn0, last_state >= 0 && last_state < 11 ? state_names[last_state] : "?", asserts);
	fflush(stdout);
}

/* DIR/gnss-esw-<N>-<ADDR>.bin, in N order */
static int
segments(const char *dir, struct gc_segment *seg, char paths[][512], int max)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	int n = 0;

	if (d == NULL) return -1;
	while ((e = readdir(d)) != NULL) {
		unsigned idx, addr;
		char tail[8];

		if (sscanf(e->d_name, "gnss-esw-%u-%x.%7s", &idx, &addr, tail) != 3 || strcmp(tail, "bin") != 0) continue;
		if (idx >= (unsigned)max) continue;
		snprintf(paths[idx], 512, "%s/%s", dir, e->d_name);
		seg[idx] = (struct gc_segment){ paths[idx], addr };
		if ((int)idx + 1 > n) n = (int)idx + 1;
	}
	closedir(d);
	for (int i = 0; i < n; i++)
		if (seg[i].path == NULL) return -1;        /* a gap */
	return n;
}

static void
on_signal(int s)
{
	(void)s;
	stop = 1;
}

static int
usage(void)
{
	fprintf(stderr, "usage: gnssrun state | gnssrun run [-t SECONDS] [-f ESW_DIR] [-c CHECKPOINT_S] [-k]\n");
	return 2;
}

int
main(int argc, char **argv)
{
	static const uint8_t pin_mux[2] = { 17, 1 }, pvt_on[1] = { 1 }, req_current[2] = { 0x0b, 0x00 };
	static const unsigned facilities[] = { 0x0e, 0x16, 0x4f, 0x97 };
	struct gc_events ev = { .text = on_text, .state = on_state, .chip_assert = on_assert, .log = on_log };
	struct gc_segment seg[8] = { { 0 } };
	static char paths[8][512];
	const char *dir = "/private/var/hakios/gnss";
	double secs = 600, checkpoint = 120, last_status, last_cp;
	bool keep = false;
	int n, opt;

	if (argc < 2) return usage();
	setvbuf(stdout, NULL, _IOLBF, 0);
	gr_reset(&st);
	t0 = mono();
	if (strcmp(argv[1], "state") == 0) {
		if (gc_open(&ev) != 0) { printf("gnssrun: /dev/hakios-gnss: %s\n", strerror(errno)); return 3; }
		/* the same question as the kernel's shub_gnss_probe: navigation stream on, CONTROL(REQ_CURRENT), off */
		int r = gc_rpc(0x1c, pvt_on, 1);
		if (r == 0) r = gc_meif(0x0003, req_current, sizeof(req_current));
		if (r == 0) gc_wait_state(0xff, 2);
		static const uint8_t pvt_off[1] = { 0 };
		(void)gc_rpc(0x1c, pvt_off, 1);
		printf("gnssrun: state: %s; last state %s, asserts %u\n", r == 0 ? "requests acknowledged" : "a request was not acknowledged",
		    last_state >= 0 && last_state < 11 ? state_names[last_state] : "none reported", asserts);
		gc_close();
		return r == 0 && last_state >= 0 ? 0 : 1;
	}
	if (strcmp(argv[1], "run") != 0) return usage();
	optind = 2;
	while ((opt = getopt(argc, argv, "t:f:c:k")) != -1) {
		switch (opt) {
		case 't': secs = atof(optarg); break;
		case 'f': dir = optarg; break;
		case 'c': checkpoint = atof(optarg); break;
		case 'k': keep = true; break;
		default: return usage();
		}
	}
	if (secs <= 0 || checkpoint < 30) return usage();
	n = segments(dir, seg, paths, 8);
	if (n <= 0) { printf("gnssrun: no ESW (gnss-esw-N-ADDR.bin, no gaps) in %s\n", dir); return 3; }
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	if (gc_open(&ev) != 0) { printf("gnssrun: /dev/hakios-gnss: %s\n", strerror(errno)); return 3; }
	printf("gnssrun: %d ESW pieces from %s; bring-up\n", n, dir);
	if (gc_ar_table_cut() < 0 || gc_rpc(0x34, pin_mux, 2) != 0 || gc_pvt("enable_log_to_host_LOG_INFO_Overwrite") != 0) {
		printf("gnssrun: FAILED before the ESW (AR cut, pin mux or log)\n"); gc_close(); return 3;
	}
	for (unsigned i = 0; i < sizeof(facilities) / sizeof(facilities[0]); i++) {
		if (gc_log_facility(facilities[i]) != 0) { printf("gnssrun: FAILED: log facility %#x\n", facilities[i]); gc_close(); return 3; }
		gc_poll(2);                                              /* a few, 2 s apart (docs/gnss.md) */
	}
	if (gc_rpc(0x1c, pvt_on, 1) != 0) { printf("gnssrun: FAILED: GnssPvtDataStart\n"); gc_close(); return 3; }
	if (gc_esw_load(seg, n) != 0) { printf("gnssrun: FAILED: the ESW did not load\n"); gc_close(); return 3; }
	printf("gnssrun: ESW loaded (%d blocks checked)\n", gc_esw_blocks());
	if (gc_engine_on() != 0) { printf("gnssrun: FAILED: the engine did not come ON\n"); status(); gc_close(); return 3; }
	if (gc_pvt("disable_indoor") != 0) { gc_close(); return 3; }
	gc_poll(1);
	if (gc_pvt("gnss_start") != 0) { printf("gnssrun: FAILED: gnss_start\n"); gc_close(); return 3; }
	printf("gnssrun: searching for %.0f s (cold start, no assistance)\n", secs);
	last_status = last_cp = mono();
	for (double tsearch = mono(); !stop && mono() - tsearch < secs;) {
		if (gc_poll(0.5) < 0) { printf("gnssrun: the device failed\n"); break; }
		if (mono() - last_status >= 10) { status(); last_status = mono(); }
		if (gr_stage(&st) < 3 && mono() - last_cp >= checkpoint) {   /* nothing tracked: let it print its table */
			(void)gc_pvt("gnss_stop");
			gc_poll(5);
			(void)gc_pvt("disable_indoor");
			gc_poll(1);
			(void)gc_pvt("gnss_start");
			last_cp = mono();
		}
	}
	if (!keep) { (void)gc_pvt("gnss_stop"); gc_poll(5); }
	status();
	printf("gnssrun: end: %s%s\n", stage_names[gr_stage(&st)], keep ? " (receiver left on)" : "");
	gc_close();
	return gr_stage(&st) == 5 ? 0 : 1;
}
