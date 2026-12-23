/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's playback through the always-on core (the AoC): its entry point set up and tied to the speakers' port, the ring
 * kept filled, and all of it undone. The AoC takes samples out of the ring at its own pace, 48000 frames a second, and drives the
 * amplifiers' port: from the source's start on there is a bit clock, with silence on it until something is fed.
 *
 * Every sample goes through the speakers' guard here (hakios.guard.c), set to its most careful, whoever made it.
 */
#include <stdint.h>
#include <kern/clock.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <sys/hakios.audio.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_sound_internal.h"

#define PERIOD_BYTES    (AOC_SOUND_PERIOD * AOC_SOUND_FRAME)
#define AHEAD_BYTES     (5 * PERIOD_BYTES)      /* 50 ms: a feeder that is late by a few periods is not heard */
#define STUCK_MS        500u                    /* a source that is on takes a period every 10 ms */
#define DRAIN_MS        100u
#define GUARD_HPF_HZ    200u                    /* the guard's own steepest choice: nothing a phone's speaker gives out is lost */

static int16_t period[AOC_SOUND_PERIOD * 2];
static bool owed[AOC_PLAY_ALL];                 /* commands that have to be taken back */
static uint64_t sent, moved_ms;                 /* bytes: what was there when the playback came up, and what was put in since */
static uint32_t before;                         /* ... of which what was there */
static struct lga_sound_played played;

static const char *
tell(enum aoc_sound_play which, bool on)
{
	struct aoc_sound_cmd c;

	aoc_sound_play_cmd(&c, which, on);
	return hakios_lga_sound_tell(LGA_SOUND_OUT, &c);
}

static void
silence(int16_t *frames, uint32_t count)
{
	for (uint32_t i = 0; i < 2 * count; i++) {
		frames[i] = 0;
	}
}

/* where the ring is now */
static const char *
look(void)
{
	struct lga_aoc_level level;
	const char *why = hakios_lga_aoc_level(hakios_lga_sound_port(LGA_SOUND_PLAY), &level);

	if (why == NULL && (!level.ring || level.to_size < 2 * PERIOD_BYTES)) {
		why = "the playback's service is not a ring of two periods or more";
	}
	if (why == NULL) {
		played.size = level.to_size;
		played.waiting = level.to_waiting;
	}
	return why;
}

const char *
hakios_lga_sound_play_feed(lga_sound_source_t source)
{
	uint64_t now = hakios_lga_sound_ms(), taken;
	const char *why = look();

	if (why != NULL) {
		return why;
	}
	taken = sent - played.waiting - before;
	if (taken != played.taken || !owed[AOC_PLAY_SOURCE]) {
		played.taken = taken;
		moved_ms = now;
	} else if (now - moved_ms >= STUCK_MS) {
		return "the always-on core takes no samples";
	}
	played.dry += played.waiting == 0 && owed[AOC_PLAY_SOURCE];
	while (played.waiting + PERIOD_BYTES <= AHEAD_BYTES && played.waiting + PERIOD_BYTES <= played.size) {
		source(period, AOC_SOUND_PERIOD);
		hakios_guard_process(period, AOC_SOUND_PERIOD);
		if ((why = hakios_lga_aoc_send(hakios_lga_sound_port(LGA_SOUND_PLAY), period, PERIOD_BYTES, 0)) != NULL) {
			return why;
		}
		played.waiting += PERIOD_BYTES;
		sent += PERIOD_BYTES;
	}
	return NULL;
}

struct lga_sound_played
hakios_lga_sound_play_state(void)
{
	return played;
}

const char *
hakios_lga_sound_play_up(void)
{
	const char *why;

	hakios_guard_configure(true, 0);
	hakios_guard_tone(GUARD_HPF_HZ, 0);
	hakios_guard_attenuation(0);            /* the amplifiers taken to be at their loudest: the most careful */
	hakios_guard_monitor(0);
	played = (struct lga_sound_played){ 0 };
	if ((why = look()) != NULL) {
		return why;
	}
	sent = before = played.waiting;
	for (unsigned which = 0; why == NULL && which < AOC_PLAY_ALL; which++) {
		if (which == AOC_PLAY_SOURCE && (why = hakios_lga_sound_play_feed(silence)) != NULL) {
			break;
		}
		/* taken back later also if its answer never comes: the command may have been obeyed */
		owed[which] = which == AOC_PLAY_SINK || which == AOC_PLAY_TIE || which == AOC_PLAY_SOURCE;
		why = tell(which, true);
		if (which == AOC_PLAY_BUFFER && why != NULL && hakios_lga_sound_online(LGA_SOUND_OUT, LGA_SOUND_PLAY)) {
			say("lga_sound: the AoC keeps its own idea of the buffer\n");   /* Android goes on without it too */
			why = NULL;
		}
	}
	moved_ms = hakios_lga_sound_ms();
	if (why != NULL) {
		hakios_lga_sound_play_down();
	}
	return why;
}

void
hakios_lga_sound_play_down(void)
{
	/* what is left in the ring is played with the amplifiers off, or it would be the start of the next playback */
	for (unsigned ms = 0; owed[AOC_PLAY_SOURCE] && ms < DRAIN_MS && look() == NULL && played.waiting != 0; ms += 10) {
		delay_for_interval(10, NSEC_PER_MSEC);
	}
	for (unsigned which = AOC_PLAY_ALL; which-- > 0; ) {
		/* an AoC that is gone has forgotten all of it */
		if (owed[which] && hakios_lga_sound_online(LGA_SOUND_OUT, LGA_SOUND_PLAY)) {
			(void)tell(which, false);
		}
		owed[which] = false;
	}
}
