/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's microphones, through the always-on core (the AoC): powered, set up and started by its commands, and what they hear
 * read out of its ring. They are on only while somebody listens.
 *
 *   lga_sound_mic=N   with lga_sound=: bit 0 the microphones at all, bit 1 the top one for iOS to pick as well, bit 3 both at once
 *                     on two channels (as abox_mic= on the Galaxy S9)
 *   at step 3 and 4   two seconds are listened to, and only their level is said (../hakios.mic_level.h); no sample is kept
 *   at step 5         /dev/hakios-mic, which iOS's audio server reads: recorded whenever it is open
 * At steps 1 and 2 nothing is asked of them.
 *
 * Both microphones are always recorded, the bottom one on the first channel and the top one on the second, as Android does;
 * which of them iOS gets is chosen here. The phone has a third; what it hears nobody has described, and it stays off.
 *
 * Sources: hakios.aoc_sound_cmd.h. Not run on a phone.
 */
#include <stdint.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <sys/hakios.audio.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.lga_sound_internal.h"
#include "hakios.mic_level.h"
#include "hakios.mic_select.h"

#define MIC_BOTTOM      0u              /* the AoC's numbers */
#define MIC_TOP         1u
#define WANT_TOP        2u              /* lga_sound_mic='s bits */
#define WANT_TWO        8u

#define TURN_MS         5u
#define IDLE_MS         50u
#define TRIAL_MS        2000u
#define DEAF_MS         1000u           /* a recording that runs gives a period every 10 ms */
#define ONLINE_MS       120000u

static uint32_t step, wanted_mics;
static bool owed[AOC_LISTEN_ALL];       /* commands that have to be taken back */
static struct mic_level level[2];
static uint64_t heard_ms;

static const char *
tell(enum aoc_sound_listen which, bool on)
{
	struct aoc_sound_cmd c;

	aoc_sound_listen_cmd(&c, which, on, MIC_BOTTOM, MIC_TOP);
	return hakios_lga_sound_tell(LGA_SOUND_IN, &c);
}

static bool
online(void)
{
	return hakios_lga_sound_online(LGA_SOUND_IN, LGA_SOUND_LISTEN);
}

/* every step is made, also after a failure; an AoC that is gone has forgotten all of it */
static void
listen_down(void)
{
	for (unsigned which = AOC_LISTEN_ALL; which-- > 0; ) {
		if (owed[which] && online()) {
			(void)tell(which, false);
		}
		owed[which] = false;
	}
}

static const char *
listen_up(void)
{
	const char *why = NULL;

	for (unsigned which = 0; why == NULL && which < AOC_LISTEN_ALL; which++) {
		/* what an earlier recording left is not this one's */
		if (which == AOC_LISTEN_SAMPLES && (why = hakios_lga_aoc_discard(hakios_lga_sound_port(LGA_SOUND_LISTEN))) != NULL) {
			break;
		}
		owed[which] = which == AOC_LISTEN_POWER_1 || which == AOC_LISTEN_POWER_2 || which == AOC_LISTEN_INPUT;
		why = tell(which, true);
	}
	if (why != NULL) {
		listen_down();
		return why;
	}
	mic_level_start(&level[0]);
	mic_level_start(&level[1]);
	heard_ms = hakios_lga_sound_ms();
	return NULL;
}

/* what has come since the last call: its level reckoned, and with `for_ios' the microphones iOS picked given to it */
static const char *
listen_read(bool for_ios)
{
	static int16_t in[AOC_SOUND_PERIOD * 2];
	uint32_t select = for_ios ? hakios_audio_input_select() : HAKIOS_MIC_MAIN, channels = hakios_mic_select_channels(select);
	const char *why;
	uint32_t n;

	while ((why = hakios_lga_aoc_receive(hakios_lga_sound_port(LGA_SOUND_LISTEN), in, sizeof(in), &n, 0)) == NULL && n >= AOC_SOUND_FRAME) {
		uint32_t frames = n / AOC_SOUND_FRAME;

		heard_ms = hakios_lga_sound_ms();
		for (uint32_t i = 0; i < frames; i++) {
			const int16_t one[2] = { in[2 * i], in[2 * i + 1] };

			mic_level_add(&level[0], one[0]);
			mic_level_add(&level[1], one[1]);
			/* in place: no frame gets wider */
			for (uint32_t c = 0; c < channels; c++) {
				in[channels * i + c] = one[hakios_mic_select_mic(select, c) == HAKIOS_MIC_TOP];
			}
		}
		if (for_ios) {
			hakios_audio_input_put(in, frames * channels);
		}
	}
	if (why == NULL && hakios_lga_sound_ms() - heard_ms >= DEAF_MS) {
		why = "the recording gives no samples";
	}
	return why;
}

static void
say_levels(void)
{
	for (unsigned i = 0; i < 2; i++) {
		const struct mic_level *l = &level[i];
		uint32_t rms = mic_level_rms10(l);

		say("lga_sound: the %s microphone: %llu frames, RMS %u.%u, peak %u of 32768, zeroes %u of 1000 (noise of this RMS has %u): %s\n",
		    i == 0 ? "bottom" : "top", l->frames, rms / 10, rms % 10, l->peak, mic_level_zero_permille(l), mic_level_noise_zero_permille(rms),
		    mic_verdict_name(mic_level_verdict(l)));
	}
}

static const char *
trial(void)
{
	uint64_t end;
	const char *why = listen_up();

	if (why != NULL) {
		return why;
	}
	for (end = hakios_lga_sound_ms() + TRIAL_MS; why == NULL && hakios_lga_sound_ms() < end; ) {
		delay_for_interval(TURN_MS, NSEC_PER_MSEC);
		why = listen_read(false);
	}
	listen_down();
	say_levels();
	return why;
}

static void
serve(void)
{
	bool failed = false;            /* until iOS opens the microphone again */

	if (!hakios_audio_input_create("the Pixel 10's microphones, through its always-on core, while iOS listens")) {
		return;
	}
	if (wanted_mics & WANT_TOP) {
		hakios_audio_input_have(HAKIOS_MIC_BIT(HAKIOS_MIC_MAIN) | HAKIOS_MIC_BIT(HAKIOS_MIC_TOP), (wanted_mics & WANT_TWO) ? 2 : 1);
	}
	for (;;) {
		const char *why = NULL;
		uint32_t select = hakios_audio_input_select();

		if (!hakios_audio_input_wanted()) {
			failed = false;
		} else if (!failed && online() && (why = listen_up()) == NULL) {
			hakios_audio_input_begin();
			while (why == NULL && hakios_audio_input_wanted()) {
				if (hakios_audio_input_select() != select) {
					select = hakios_audio_input_select();
					hakios_audio_input_begin();     /* a frame may have another width now */
				}
				why = listen_read(true);
				delay_for_interval(TURN_MS, NSEC_PER_MSEC);
			}
			listen_down();
			say_levels();
		}
		if (why != NULL) {
			say("lga_sound: the microphones: %s\n", why);
			failed = online();      /* a core that crashed: again once it is back */
		}
		delay_for_interval(IDLE_MS, NSEC_PER_MSEC);
	}
}

static void
service(void *arg __unused, wait_result_t result __unused)
{
	const char *why = hakios_lga_sound_open(LGA_SOUND_IN, LGA_SOUND_LISTEN);

	thread_set_thread_name(current_thread(), "lga_sound_mic");
	for (uint32_t ms = 0; why == NULL && !online(); ms += 100) {
		if (ms >= ONLINE_MS) {
			why = "the always-on core does not offer the recording";
		}
		delay_for_interval(100, NSEC_PER_MSEC);
	}
	if (why == NULL && step >= LGA_SOUND_SERVE) {
		serve();
	} else if (why == NULL) {
		why = trial();
	}
	say("lga_sound: the microphones' part is over%s%s\n", why != NULL ? ": " : "", why != NULL ? why : "");
	thread_terminate(current_thread());
}

void
hakios_lga_sound_mic_begin(uint32_t at_step, uint32_t mics)
{
	thread_t thread;

	if ((mics & 1u) == 0 || at_step < LGA_SOUND_SILENCE) {
		return;
	}
	step = at_step;
	wanted_mics = mics;
	if (kernel_thread_start(service, NULL, &thread) != KERN_SUCCESS) {
		say("lga_sound: no thread for the microphones\n");
		return;
	}
	thread_deallocate(thread);
}
