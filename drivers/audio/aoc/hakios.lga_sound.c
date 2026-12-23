/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's sound for iOS: what is written to /dev/hakios-audio goes through the speakers' guard into the ring of the
 * always-on core (the AoC, ../../soc/lga/aoc), which plays it on the two amplifiers' port; the microphones come back the same way
 * (hakios.lga_sound_mic.c). This file is the steps of a first run, and the speakers' thread.
 *
 *   lga_sound=1   a look: whether the AoC has the services, and how large they are. Nothing is sent to it
 *   lga_sound=2   ... then one question, which changes nothing: the state of its sound processor
 *   lga_sound=3   ... then three seconds of silence played, with the amplifiers held in reset: how fast the AoC takes the samples
 *   lga_sound=4   the same three seconds with the amplifiers on, muted. With lga_sound_tone=1 as well: the first sound, one second
 *                 of a very quiet tone in the middle of it
 *   lga_sound=5   instead of the three seconds: what iOS plays, whenever it plays
 * Nothing is done without lga_sound=. It needs lga_aoc=5 and, from step 3 on, what the amplifiers' driver needs (lga_cpm=3,
 * lga_gpio=2, lga_spi=3) and no lga_amp=.
 *
 *   lga_sound_below=N   step 5: how far the amplifiers' volume stays under their cap, in eighths of a dB; 96 (12 dB) if not given.
 *                       The cap itself (hakios.cs35l43.h) is not an argument
 *   lga_sound_mic=N     the microphones too: hakios.lga_sound_mic.c
 *
 * HOW LOUD. No program protects these speakers here, so three things hold them back, one behind the other: the
 * amplifier's caps (5 dB of gain, -12 dB of volume, no boost), the guard on every sample, and step 5's 12 dB more. The tone is at
 * 20 dB under full scale, the volume 12 dB under its cap.
 *
 * The order is the one with which both speakers have played on the Pixel 10 Pro Fold: the AoC's side first, so that there is a bit
 * clock; both amplifiers locked to it before either opens; and to stop, the amplifiers first, while there still is one.
 *
 * Sources: hakios.aoc_sound_cmd.h. Not run on a phone.
 */
#include <stdint.h>
#include <kern/clock.h>
#include <kern/sched_prim.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <mach/mach_types.h>
#include <machine/atomic.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.audio.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.cs35l43.h"
#include "hakios.lga_amp.h"
#include "hakios.lga_board.h"
#include "hakios.lga_sound_internal.h"
#include "hakios.sound_feed.h"

#define START_WAIT_MS   2000u           /* after the drivers it stands on */
#define ONLINE_MS       120000u         /* the AoC's firmware is read once the phone's storage is there */
#define TURN_MS         5u
#define TRIAL_MS        3000u
#define SETTLE_MS       500u            /* a trial's first part, not counted in the rate */
#define TONE_AT_MS      1000u
#define TONE_FRAMES     AOC_SOUND_RATE  /* one second ... */
#define FADE_FRAMES     960u            /* ... with 20 ms up and 20 ms down */
#define TONE_VOLUME     (-192)          /* eighths of a dB */
#define BELOW_USUAL     96u
#define BELOW_MOST      ((uint32_t)(CS35L43_VOLUME_MAX - CS35L43_VOLUME_MIN))

/* step 5 */
#define SINK_FRAMES     16384u          /* a third of a second */
#define BACKLOG_KEEP    1920u           /* 40 ms: the audio server writes in pieces of up to that */
#define BACKLOG_MOST    4800u           /* 100 ms */
#define SILENT_PEAK     8u              /* of 32768: no sound to wake the amplifiers for */
#define PLAYS_MS        100u            /* sound this young is playing now */
#define QUIET_MS        3000u
#define VOLUME_MS       100u
#define CHECK_MS        1000u
#define REPORT_MS       5000u
#define IDLE_MS         100u            /* a turn while nothing plays: the sink's ring must not fill up with silence in it */
#define FAILURES_MOST   3u              /* in a row */

static uint32_t step, tone_wanted, below = BELOW_USUAL, mics;

/* ---- what is played ---- */
static void
play_silence(int16_t *frames, uint32_t count)
{
	for (uint32_t i = 0; i < 2 * count; i++) {
		frames[i] = 0;
	}
}

static uint32_t tone_phase, tone_at;    /* frames of the tone so far */

static void
play_tone(int16_t *frames, uint32_t count)
{
	for (uint32_t i = 0; i < count; i++) {
		uint32_t left = TONE_FRAMES - tone_at, edge = tone_at < left ? tone_at : left;
		int32_t v = left == 0 ? 0 : sound_tone(&tone_phase);

		v = v * (int32_t)(edge < FADE_FRAMES ? edge : FADE_FRAMES) / (int32_t)FADE_FRAMES;
		frames[2 * i] = frames[2 * i + 1] = (int16_t)v;
		tone_at += left != 0;
	}
}

static int16_t sink_ring[SINK_FRAMES * 2];
static struct sound_feed sink = { .ring = sink_ring, .size = SINK_FRAMES };
static uint64_t sounded_ms, sink_lost;  /* when the last sound was written (0: never); written by iOS's thread */
static uint32_t sink_peak;
static uint32_t ios_below, sink_short;  /* the speakers' thread's own */

/* iOS's thread: it must not wait */
static uint32_t
sink_takes(const int16_t *frames, uint32_t count)
{
	uint32_t peak, taken = sound_feed_put(&sink, frames, count, &peak);

	sink_lost += count - taken;
	if (peak > SILENT_PEAK) {
		sink_peak = peak > sink_peak ? peak : sink_peak;
		os_atomic_store(&sounded_ms, hakios_lga_sound_ms(), release);
		thread_wakeup((event_t)&sounded_ms);
	}
	return taken;
}

static void
play_sink(int16_t *frames, uint32_t count)
{
	uint32_t n = sound_feed_take(&sink, frames, count);

	sink_short += n != 0 && n < count;
	sound_turn_down(frames, 2 * n, ios_below);
	play_silence(frames + 2 * n, count - n);
}

/* no more than `keep' frames behind iOS */
static void
catch_up(uint32_t keep)
{
	uint32_t have = sink.head - sink.tail;

	if (have > keep) {
		sink.tail += have - keep;
	}
}

/* ---- the steps ---- */
static const char *
look(void)
{
	static const char *const what[LGA_SOUND_SERVICES] = { AOC_SOUND_OUT_CONTROL, AOC_SOUND_PLAY_RING };
	const char *why = hakios_lga_sound_open(LGA_SOUND_OUT, LGA_SOUND_PLAY);

	for (uint32_t ms = 0; why == NULL && !hakios_lga_sound_online(LGA_SOUND_OUT, LGA_SOUND_PLAY); ms += 100) {
		if (ms >= ONLINE_MS) {
			return "the always-on core does not offer the playback: does lga_aoc=5 say that it runs?";
		}
		delay_for_interval(100, NSEC_PER_MSEC);
	}
	for (unsigned i = LGA_SOUND_OUT; why == NULL && i <= LGA_SOUND_PLAY; i++) {
		struct lga_aoc_level level;

		why = hakios_lga_aoc_level(hakios_lga_sound_port(i), &level);
		if (why == NULL) {
			say("lga_sound: %s: a %s, %u to the core (%u waiting), %u from it (%u), messages of %u bytes at most\n", what[i],
			    level.ring ? "ring" : "queue", level.to_size, level.to_waiting, level.from_size, level.from_waiting, level.message_max);
		}
	}
	return why;
}

static const char *
ask(void)
{
	struct aoc_sound_cmd c;
	const char *why;

	aoc_sound_state_cmd(&c);
	why = hakios_lga_sound_tell(LGA_SOUND_OUT, &c);
	if (why == NULL) {
		say("lga_sound: the always-on core answers: its sound processor's state is %u\n", c.bytes[8]);
	}
	return why;
}

/* steps 3 and 4 */
static const char *
trial(bool amps, bool tone)
{
	uint64_t start, settled = 0;
	struct lga_sound_played s;
	const char *why = hakios_lga_sound_play_up();
	uint32_t ms = 0, checked = 0;

	if (why != NULL) {
		return why;
	}
	if (amps) {
		why = hakios_lga_amps_on(tone ? TONE_VOLUME : CS35L43_MUTE);
		amps = why == NULL;
	}
	start = hakios_lga_sound_ms();
	while (why == NULL && (ms = (uint32_t)(hakios_lga_sound_ms() - start)) < TRIAL_MS) {
		why = hakios_lga_sound_play_feed(tone && ms >= TONE_AT_MS ? play_tone : play_silence);
		if (ms < SETTLE_MS) {
			settled = hakios_lga_sound_play_state().taken;
		}
		if (why == NULL && amps && ms / 100 != checked) {
			checked = ms / 100;
			why = hakios_lga_amps_check();
		}
		delay_for_interval(TURN_MS, NSEC_PER_MSEC);
	}
	if (amps) {
		hakios_lga_amps_off();
	}
	s = hakios_lga_sound_play_state();
	hakios_lga_sound_play_down();
	if (why == NULL) {
		say("lga_sound: the core took %llu bytes a second (192000 is 48 kHz, two channels), ran out of them %u times, its ring has "
		    "%u bytes; the amplifiers: %s\n", (s.taken - settled) * 1000 / (ms - SETTLE_MS), s.dry, s.size,
		    !amps ? "in reset" : tone ? "on, with the tone" : "on, muted");
	}
	return why;
}

/* ---- step 5 ---- */
static struct {
	bool playing, muted;
	unsigned failures;
	uint64_t volume_ms, checked_ms, said_ms;
	uint64_t sounded_ms;                    /* the last sound, as the turn saw it */
} now_;

static void
follow_volume(uint64_t now)
{
	uint32_t b, generation;
	bool m = false;

	if (now - now_.volume_ms < VOLUME_MS) {
		return;
	}
	now_.volume_ms = now;
	if (!hakios_audio_volume(&b, &m, &generation)) {
		return;
	}
	if (m != now_.muted) {
		say("lga_sound: iOS %s\n", m ? "mutes: the amplifiers stay off" : "unmutes");
		now_.muted = m;
	}
	if (b != ios_below) {
		say("lga_sound: iOS's volume: %u.%03u dB under the loudest\n", b / 8, b % 8 * 125);
		ios_below = b;
	}
}

static void
report(void)
{
	struct lga_sound_played s = hakios_lga_sound_play_state();
	struct hakios_guard_report g;

	hakios_guard_take_report(&g);
	say("lga_sound: %llu bytes taken, %u times dry; from iOS: at most %u of 32768, %llu frames lost, %u periods short\n", s.taken, s.dry,
	    sink_peak, sink_lost, sink_short);
	say("lga_sound: the guard: at most %u in, %u out; its least gain %d tenths of a dB, %u frames limited\n", g.peak_in, g.peak_out,
	    hakios_guard_decibels(g.least_gain * g.least_gain >> 30), g.limited_frames);
	sink_peak = 0;
}

/* everything off, in the order that is silent; `why' NULL: because nothing is to be played */
static void
rest(const char *why)
{
	hakios_lga_amps_off();
	hakios_lga_sound_play_down();
	now_.playing = false;
	report();
	if (why == NULL) {
		now_.failures = 0;
		return;
	}
	/* an AoC that crashed is started again by its own driver, which has its own limit */
	if (hakios_lga_sound_online(LGA_SOUND_OUT, LGA_SOUND_PLAY)) {
		now_.failures++;
	}
	say("lga_sound: stopped: %s\n", why);
}

static void
begin(uint64_t now)
{
	const char *why = hakios_lga_sound_play_up();

	if (why == NULL) {
		why = hakios_lga_amps_on(CS35L43_VOLUME_MAX - (int)below);
		if (why != NULL) {
			hakios_lga_sound_play_down();
		}
	}
	if (why != NULL) {
		now_.failures += hakios_lga_sound_online(LGA_SOUND_OUT, LGA_SOUND_PLAY);
		say("lga_sound: iOS plays, but: %s\n", why);
		return;
	}
	now_.playing = true;
	now_.checked_ms = now_.said_ms = now;
	say("lga_sound: iOS plays: the amplifiers are on, %u eighths of a dB under their cap\n", below);
}

static void
serve_turn(uint64_t now)
{
	uint64_t last = os_atomic_load(&sounded_ms, acquire), since = now > last ? now - last : 0;
	const char *why = NULL;

	now_.sounded_ms = last;
	follow_volume(now);
	if (!now_.playing) {
		catch_up(BACKLOG_KEEP);         /* a ring that is full takes nothing, and so would not say that iOS plays */
		if (!now_.muted && last != 0 && since < PLAYS_MS && hakios_lga_sound_online(LGA_SOUND_OUT, LGA_SOUND_PLAY)) {
			begin(now);
		}
		return;
	}
	if (now_.muted || since > QUIET_MS) {
		say("lga_sound: %s: the amplifiers go off\n", now_.muted ? "muted" : "three seconds of silence");
		rest(NULL);
		return;
	}
	if (!hakios_lga_sound_online(LGA_SOUND_OUT, LGA_SOUND_PLAY)) {
		why = "the always-on core is gone";
	}
	if (why == NULL) {
		if (sink.head - sink.tail > BACKLOG_MOST) {
			catch_up(BACKLOG_KEEP);
		}
		why = hakios_lga_sound_play_feed(play_sink);
	}
	if (why == NULL && now - now_.checked_ms >= CHECK_MS) {
		now_.checked_ms = now;
		why = hakios_lga_amps_check();
	}
	if (why == NULL && now - now_.said_ms >= REPORT_MS) {
		now_.said_ms = now;
		report();
	}
	if (why != NULL) {
		rest(why);
	}
}

/* until the next turn: a sound of iOS's ends the wait while nothing plays */
static void
wait_turn(void)
{
	if (now_.playing) {
		delay_for_interval(TURN_MS, NSEC_PER_MSEC);
		return;
	}
	assert_wait_timeout((event_t)&sounded_ms, THREAD_UNINT, IDLE_MS, NSEC_PER_MSEC);
	if (os_atomic_load(&sounded_ms, acquire) != now_.sounded_ms) {
		thread_wakeup((event_t)&sounded_ms);    /* it was written between the turn's look and the wait */
	}
	thread_block(THREAD_CONTINUE_NULL);
}

static void
serve(void)
{
	hakios_audio_set_sink("the Pixel 10's speakers, through its always-on core", sink_takes);
	while (now_.failures < FAILURES_MOST) {
		serve_turn(hakios_lga_sound_ms());
		wait_turn();
	}
	hakios_audio_set_sink("nothing (the Pixel 10's speakers failed)", NULL);
	say("lga_sound: failed %u times in a row: no more sound until the next start\n", FAILURES_MOST);
}

/* ---- the thread ---- */
static void
service(void *arg __unused, wait_result_t result __unused)
{
	const char *why;

	thread_set_thread_name(current_thread(), "lga_sound");
	if (step >= LGA_SOUND_SERVE) {
		hakios_audio_init();            /* /dev/hakios-audio */
	}
	why = look();
	if (why == NULL && step >= LGA_SOUND_ASK) {
		why = ask();
	}
	if (why == NULL && step >= LGA_SOUND_SILENCE) {
		why = hakios_lga_amps_hold();   /* the port is about to run, and nobody knows how the boot loader left them */
	}
	if (why == NULL && step >= LGA_SOUND_SERVE) {
		serve();
	} else if (why == NULL && step >= LGA_SOUND_SILENCE) {
		why = trial(step >= LGA_SOUND_AMPS, step >= LGA_SOUND_AMPS && tone_wanted == 1);
	}
	say("lga_sound: step %u is over%s%s\n", step, why != NULL ? ": " : "", why != NULL ? why : "");
	thread_terminate(current_thread());
}

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	thread_t thread;

	if (!lga_board_is_phone()) {
		say("lga_sound: this is not a Pixel 10: nothing started\n");
		return;
	}
	if (kernel_thread_start(service, NULL, &thread) != KERN_SUCCESS) {
		say("lga_sound: no thread to work in: nothing started\n");
		return;
	}
	thread_deallocate(thread);
	if (mics != 0) {
		hakios_lga_sound_mic_begin(step, mics);
	}
}

__startup_func
static void
lga_sound_init(void)
{
	static thread_call_t start_call;
	uint64_t deadline;

	if (!PE_parse_boot_argn("lga_sound", &step, sizeof(step)) || step == 0) {
		return;
	}
	if (step > LGA_SOUND_SERVE) {
		say("lga_sound: no step %u: nothing started\n", step);
		return;
	}
	PE_parse_boot_argn("lga_sound_tone", &tone_wanted, sizeof(tone_wanted));
	PE_parse_boot_argn("lga_sound_below", &below, sizeof(below));
	PE_parse_boot_argn("lga_sound_mic", &mics, sizeof(mics));
	below = below > BELOW_MOST ? BELOW_MOST : below;
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("lga_sound: no call to start from: nothing started\n");
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_sound_init);
