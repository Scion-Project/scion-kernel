/*
 * SPDX-License-Identifier: MIT-0
 * receiver_s9.c: the S9's receiver, the GNSS side of the BCM4775 behind /dev/hakios-gnss: brought up with gnss_bringup.h,
 * its on-chip engine's NMEA read out of the hub's log text. The hub stays powered between two searches.
 */
#include "gnss_bringup.h"
#include "nmea_receiver.h"
#include "provider.h"
#include "receiver.h"

static struct receiver_options opt;
static struct nmea_receiver nmea;
static bool is_open, powered;
static double since_checkpoint;

static void
on_text(const char *line, void *ctx)
{
	char s[200];

	(void)ctx;
	if (gr_onchip_sentence(line, s, sizeof(s))) nr_sentence(&nmea, s);
	else (void)gr_chunk(&nmea.rep, line);
}

static void
on_log(const char *line, void *ctx)
{
	(void)ctx;
	provider_say("chip: %s", line);         /* gnss_chip's own messages: steps, ids, counts */
}

static void s9_options(const struct receiver_options *o) { opt = *o; }
static bool s9_opened(void) { return is_open; }

static const char *
s9_start(void)
{
	static const struct gc_events ev = { .text = on_text, .log = on_log };
	static struct gb_esw esw;
	const char *failed;

	if (!is_open && gc_open(&ev) != 0) return "open /dev/hakios-gnss";
	is_open = true;
	if (!powered) {
		if (gb_find_esw(opt.esw_dir, &esw) < 0) return "no ESW";
		if ((failed = gb_power_on(&esw)) != NULL) return failed;
		powered = true;
	}
	if (gb_search_start(opt.multi) != 0) return "gnss_start";
	nr_reset(&nmea);
	since_checkpoint = 0;
	return NULL;
}

static void
s9_stop(void)
{
	(void)gb_search_stop();
	gc_poll(2);
}

static void
s9_close(void)
{
	if (is_open) gc_close();
	is_open = powered = false;
}

static void
s9_searching(double passed)
{
	since_checkpoint += passed;
	if (gr_stage(&nmea.rep) >= 3 || since_checkpoint < opt.checkpoint_s) return;
	(void)gb_search_stop();         /* nothing tracked: restart the search (it prints its table) */
	gc_poll(5);
	(void)gb_search_start(opt.multi);
	since_checkpoint = 0;
}

static void
s9_report(const char *state)
{
	const struct gr_state *r = &nmea.rep;

	provider_say("receiver %s: stage %d, GPS det %u/%u PR %u, GLO %u/%u, GAL %u/%u, BDS %u/%u, NMEA %u (bad %u), "
	    "epochs %u, fixes %u, used %d, HDOP %.1f, best C/N0 %d", state, gr_stage(r), r->det[GR_GPS], r->att[GR_GPS],
	    r->valid_pr[GR_GPS], r->det[GR_GLO], r->att[GR_GLO], r->det[GR_GAL], r->att[GR_GAL], r->det[GR_BDS],
	    r->att[GR_BDS], r->sentences, r->bad_checksum, nmea.nf.epochs, nmea.nf.fixes, r->sats_used, r->hdop, r->best_cn0);
}

static void
s9_tally(unsigned *epochs, unsigned *fixes)
{
	*epochs = nmea.nf.epochs;
	*fixes = nmea.nf.fixes;
}

const struct receiver receiver_s9 = {
	"/dev/hakios-gnss", s9_options, s9_start, s9_stop, gc_poll, s9_close, s9_opened, s9_searching, s9_report, s9_tally,
};
