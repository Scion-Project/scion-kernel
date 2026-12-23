/* SPDX-License-Identifier: MIT-0 */
/*
 * What the four files of the Pixel 10's sound share: hakios.lga_sound.c (its steps and the speakers' thread),
 * hakios.lga_sound_play.c (the playback through the AoC), hakios.lga_sound_mic.c (the microphones and their thread) and
 * hakios.lga_sound_ctl.c (the four services, and one command told and answered).
 *
 * The speakers' thread alone uses the output control and the playback's ring, the microphones' thread alone the input control and
 * the recording's ring; so nothing here has a lock. A function that gives text gives NULL when it is done, else why not.
 */
#ifndef _HAKIOS_LGA_SOUND_INTERNAL_H_
#define _HAKIOS_LGA_SOUND_INTERNAL_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.aoc_sound_cmd.h"
#include "hakios.lga_aoc.h"

enum lga_sound_step { LGA_SOUND_LOOK = 1, LGA_SOUND_ASK, LGA_SOUND_SILENCE, LGA_SOUND_AMPS, LGA_SOUND_SERVE };

/* ---- the services (hakios.lga_sound_ctl.c) ---- */
enum lga_sound_service { LGA_SOUND_OUT, LGA_SOUND_PLAY, LGA_SOUND_IN, LGA_SOUND_LISTEN, LGA_SOUND_SERVICES };

/* a control and the ring that goes with it, for the thread that uses them */
const char *hakios_lga_sound_open(enum lga_sound_service control, enum lga_sound_service ring);
bool hakios_lga_sound_online(enum lga_sound_service control, enum lga_sound_service ring);
struct lga_aoc_port *hakios_lga_sound_port(enum lga_sound_service which);
/* sent, and its answer waited for; done: c has the answer's bytes */
const char *hakios_lga_sound_tell(enum lga_sound_service control, struct aoc_sound_cmd *c);
uint64_t hakios_lga_sound_ms(void);

/* ---- the playback (hakios.lga_sound_play.c) ---- */
/* makes the next frames; what it gives goes through the speakers' guard before it goes anywhere */
typedef void (*lga_sound_source_t)(int16_t *frames, uint32_t count);

/* everything up to the source on, with silence in the ring; the amplifiers are to follow. On a failure it is down again */
const char *hakios_lga_sound_play_up(void);
/* as many frames as the ring is to be ahead; to be called at least every 10 ms */
const char *hakios_lga_sound_play_feed(lga_sound_source_t source);
/* the amplifiers have to be off. Every step is made, also after a failure */
void hakios_lga_sound_play_down(void);

struct lga_sound_played {
	uint64_t taken;                         /* bytes the AoC has taken since the playback came up */
	uint32_t dry;                           /* how often it had run out of them */
	uint32_t waiting, size;                 /* its ring, now */
};
struct lga_sound_played hakios_lga_sound_play_state(void);

/* ---- the microphones (hakios.lga_sound_mic.c) ---- */
/* their thread; `mics' is lga_sound_mic='s value, not 0 */
void hakios_lga_sound_mic_begin(uint32_t step, uint32_t mics);

#endif /* _HAKIOS_LGA_SOUND_INTERNAL_H_ */
