/* SPDX-License-Identifier: MIT-0 */
/*
 * What the Pixel 10's always-on core (the AoC) is told so that sound flows, and what its answers mean. Plain C with no kernel
 * headers; it keeps nothing and says nothing (tools/lga-sound-test.sh). hakios.lga_sound_ctl.c carries the messages.
 *
 * A command goes to one of two services, "audio_output_control" and "audio_input_control", little endian, without gaps:
 *   u8 type (0), u8 counter, u16 length of the whole command, u16 number, i16 status, then its own fields
 * and is answered on the same service: the command again with its status filled in (under 0: refused), or four bytes of an
 * error alone. Two of the microphones' come back under another number (103 and 118); the two that set an entry point up may.
 *
 * To play:   the entry point's format, its buffer, the sink awake, the entry point tied to the sink, its volume; samples into
 *            its ring; then the source on. To stop, the source off, the tie undone, the sink idle.
 * To listen: each microphone's power, the DC filter, the level, the format, the buffer, which microphone is which channel, the
 *            start; what is old in the ring thrown away; then the samples started. To stop, the stop and the power off.
 *
 * One format here: 48000 frames a second, two channels, 16 bits, left first. The entry point is number 1, whose ring is the
 * service "audio_playback1": Android's ordinary playback. Number 0 is its other way in and does not reach the speakers.
 * Sinks: 0 the speakers (the port TDM 0 to both amplifiers), 2 Bluetooth, 3 USB, 4 the modem. Only 0 is used.
 *
 * Sources: the messages' layout and numbers: Google's aoc-interface-lga.h (Apache-2.0). Which are sent, in which order and
 * with which values: Google's aoc_alsa driver (GPL-2.0) and the Pixel 10 Pro Fold's Linux, lga-aoc-audio.c (GPL-2.0,
 * omamobile/linux-omamobile pull request 461), on which both speakers and two microphones have worked; read for the facts, no
 * code taken. The microphones' level and filter: read from the phone's own mixer_paths.xml by a separate reader
 * (docs/pixel10-audio.md).
 */
#ifndef HAKIOS_AOC_SOUND_CMD_H
#define HAKIOS_AOC_SOUND_CMD_H

#include <stdbool.h>
#include <stdint.h>

#define AOC_SOUND_OUT_CONTROL   "audio_output_control"
#define AOC_SOUND_IN_CONTROL    "audio_input_control"
#define AOC_SOUND_PLAY_RING     "audio_playback1"
#define AOC_SOUND_LISTEN_RING   "audio_capture0"

#define AOC_SOUND_RATE          48000u
#define AOC_SOUND_FRAME         4u              /* bytes: two channels of 16 bits */
#define AOC_SOUND_PERIOD        480u            /* frames: 10 ms */
#define AOC_SOUND_PERIODS       4u

#define AOC_SOUND_ENTRY         1u              /* the entry point that is played through */
#define AOC_SOUND_SPEAKERS      0u              /* its sink */
#define AOC_SOUND_VOLUME        1000u           /* what Android always sends: as loud as the samples are */
#define AOC_SOUND_RECORDER      8u              /* the number of Android's ordinary recording */
#define AOC_SOUND_MIC_GAIN_DB   22u             /* Android's for the phone's own microphones; the AoC starts at -40 */
#define AOC_SOUND_NO_MIC        0xffu

#define AOC_SOUND_ROOM          40u             /* no command here is longer */

struct aoc_sound_cmd {
	uint8_t bytes[AOC_SOUND_ROOM];
	uint32_t n;
	uint16_t answer;                        /* the number its answer has; 0: any */
	const char *what;                       /* for the log */
};

enum aoc_sound_answer { AOC_ANSWER_OTHER, AOC_ANSWER_DONE, AOC_ANSWER_REFUSED };

static inline void
aoc_sound_u8(struct aoc_sound_cmd *c, uint32_t v)
{
	c->bytes[c->n++] = (uint8_t)v;
}

static inline void
aoc_sound_u32(struct aoc_sound_cmd *c, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++) {
		aoc_sound_u8(c, v >> (8 * i));
	}
}

static inline void
aoc_sound_begin(struct aoc_sound_cmd *c, uint32_t number, const char *what)
{
	*c = (struct aoc_sound_cmd){ .bytes = { [4] = (uint8_t)number, [5] = (uint8_t)(number >> 8) }, .n = 8,
		                     .answer = (uint16_t)number, .what = what };
}

static inline void
aoc_sound_end(struct aoc_sound_cmd *c)
{
	c->bytes[2] = (uint8_t)c->n;
	c->bytes[3] = (uint8_t)(c->n >> 8);
}

/* the format every stream here has: channels, 16 bits, 48000 Hz, whole numbers, from the first channel on */
static inline void
aoc_sound_format(struct aoc_sound_cmd *c)
{
	aoc_sound_u8(c, 2);
	aoc_sound_u8(c, 1);
	aoc_sound_u8(c, 5);
	aoc_sound_u8(c, 1);
	aoc_sound_u8(c, 0);
}

/* a value of one part of the AoC's own mixer */
static inline void
aoc_sound_value(struct aoc_sound_cmd *c, uint32_t block, uint32_t component, uint32_t key, uint32_t value)
{
	aoc_sound_u8(c, block);
	aoc_sound_u8(c, component);
	aoc_sound_u32(c, key);
	aoc_sound_u32(c, value);
}

/* a question that changes nothing: the answer's first byte of its own is the state of the AoC's sound processor */
static inline void
aoc_sound_state_cmd(struct aoc_sound_cmd *c)
{
	aoc_sound_begin(c, 233, "the sound processor's state");
	aoc_sound_u8(c, 0);
	aoc_sound_end(c);
}

/* ---- playing ---- */
enum aoc_sound_play { AOC_PLAY_FORMAT, AOC_PLAY_BUFFER, AOC_PLAY_SINK, AOC_PLAY_TIE, AOC_PLAY_VOLUME, AOC_PLAY_SOURCE, AOC_PLAY_ALL };

static inline void
aoc_sound_play_cmd(struct aoc_sound_cmd *c, enum aoc_sound_play which, bool on)
{
	switch (which) {
	case AOC_PLAY_FORMAT:
		aoc_sound_begin(c, 206, "the playback's format");
		aoc_sound_u32(c, 0);                    /* no address: it has its ring */
		aoc_sound_u32(c, 48000);                /* the "watermark" Android sends */
		aoc_sound_u32(c, 0);
		aoc_sound_format(c);
		aoc_sound_u8(c, AOC_SOUND_ENTRY);
		aoc_sound_u8(c, 1);                     /* the ring goes round */
		aoc_sound_u8(c, 0);                     /* playing */
		c->answer = 0;
		break;
	case AOC_PLAY_BUFFER:
		aoc_sound_begin(c, 298, "the playback's buffer");
		aoc_sound_u8(c, AOC_SOUND_ENTRY);
		aoc_sound_u32(c, AOC_SOUND_PERIODS * AOC_SOUND_PERIOD * AOC_SOUND_FRAME);
		aoc_sound_u32(c, AOC_SOUND_PERIOD * AOC_SOUND_FRAME);
		aoc_sound_u8(c, 0);
		c->answer = 0;
		break;
	case AOC_PLAY_SINK:
		aoc_sound_begin(c, 270, on ? "the speakers' port awake" : "the speakers' port idle");
		aoc_sound_u8(c, AOC_SOUND_SPEAKERS);
		aoc_sound_u8(c, on);
		aoc_sound_u8(c, 0);                     /* no time stamps */
		break;
	case AOC_PLAY_TIE:
		aoc_sound_begin(c, 271, on ? "the playback tied to the speakers' port" : "the playback let go of the speakers' port");
		aoc_sound_u8(c, AOC_SOUND_ENTRY);
		aoc_sound_u8(c, AOC_SOUND_SPEAKERS);
		aoc_sound_u8(c, on);
		break;
	case AOC_PLAY_VOLUME:
		aoc_sound_begin(c, 209, "the playback's volume");
		aoc_sound_value(c, 16 + AOC_SOUND_SPEAKERS, 0, AOC_SOUND_ENTRY, AOC_SOUND_VOLUME);
		break;
	default:
		aoc_sound_begin(c, 201, on ? "the playback on" : "the playback off");
		aoc_sound_u8(c, AOC_SOUND_ENTRY);
		aoc_sound_u8(c, on);
		break;
	}
	aoc_sound_end(c);
}

/* ---- listening: `first' and `second' are the microphones of the two channels, by the AoC's numbers ---- */
enum aoc_sound_listen { AOC_LISTEN_POWER_1, AOC_LISTEN_POWER_2, AOC_LISTEN_FILTER, AOC_LISTEN_LEVEL, AOC_LISTEN_FORMAT, AOC_LISTEN_BUFFER,
	                AOC_LISTEN_WHICH, AOC_LISTEN_INPUT, AOC_LISTEN_SAMPLES, AOC_LISTEN_ALL };

static inline void
aoc_sound_listen_cmd(struct aoc_sound_cmd *c, enum aoc_sound_listen which, bool on, uint8_t first, uint8_t second)
{
	uint32_t mics = 1u << first | 1u << second;

	switch (which) {
	case AOC_LISTEN_POWER_1:
	case AOC_LISTEN_POWER_2:
		aoc_sound_begin(c, on ? 203 : 204, on ? "a microphone's power on" : "a microphone's power off");
		aoc_sound_u8(c, which == AOC_LISTEN_POWER_1 ? first : second);
		break;
	case AOC_LISTEN_FILTER:
		aoc_sound_begin(c, 252, "the microphones' DC filter");
		aoc_sound_u8(c, 1);
		break;
	case AOC_LISTEN_LEVEL:
		aoc_sound_begin(c, 233, "the microphones' level");
		aoc_sound_value(c, 136, 30, 16, AOC_SOUND_MIC_GAIN_DB);
		break;
	case AOC_LISTEN_FORMAT:
		aoc_sound_begin(c, 224, "the recording's format");
		aoc_sound_format(c);
		aoc_sound_u8(c, mics);
		aoc_sound_u8(c, AOC_SOUND_PERIOD * 1000 / AOC_SOUND_RATE);
		aoc_sound_u8(c, AOC_SOUND_PERIODS);
		aoc_sound_u8(c, first);
		aoc_sound_u8(c, second);
		aoc_sound_u8(c, AOC_SOUND_NO_MIC);
		aoc_sound_u8(c, AOC_SOUND_NO_MIC);
		aoc_sound_u8(c, 5);                     /* 48000 Hz */
		aoc_sound_u8(c, 0);                     /* the microphones as they are */
		c->answer = 103;
		break;
	case AOC_LISTEN_BUFFER:
		aoc_sound_begin(c, 359, "the recording's buffer");
		aoc_sound_u8(c, AOC_SOUND_RECORDER);
		aoc_sound_u32(c, AOC_SOUND_PERIODS * AOC_SOUND_PERIOD * AOC_SOUND_FRAME);
		aoc_sound_u32(c, AOC_SOUND_PERIOD * AOC_SOUND_FRAME);
		c->answer = 118;
		break;
	case AOC_LISTEN_WHICH:
		aoc_sound_begin(c, 233, "which microphone is which channel");
		aoc_sound_value(c, 139, 0, 0, first | (uint32_t)second << 8 | AOC_SOUND_NO_MIC << 16 | AOC_SOUND_NO_MIC << 24);
		break;
	case AOC_LISTEN_INPUT:
		aoc_sound_begin(c, on ? 208 : 209, on ? "the recording started" : "the recording stopped");
		if (on) {
			aoc_sound_u8(c, 1);             /* from the phone's own microphones */
		}
		break;
	default:
		aoc_sound_begin(c, 293, "the recording's samples");
		break;
	}
	aoc_sound_end(c);
}

/* ---- the answer ---- */
/* what `n' bytes mean for the command c, sent with that counter; *status: the AoC's own number when it is a refusal */
static inline enum aoc_sound_answer
aoc_sound_answer(const struct aoc_sound_cmd *c, const uint8_t *a, uint32_t n, int32_t *status)
{
	*status = 0;
	if (n == 4) {
		*status = (int32_t)((uint32_t)a[0] | (uint32_t)a[1] << 8 | (uint32_t)a[2] << 16 | (uint32_t)a[3] << 24);
		return AOC_ANSWER_REFUSED;
	}
	/* an answer that came late belongs to a command of before: its number or its counter says so */
	if (n < 8 || a[0] != 0 || (uint32_t)(a[2] | a[3] << 8) != n || (c->answer != 0 && (a[4] | a[5] << 8) != c->answer) ||
	    (c->answer == (c->bytes[4] | c->bytes[5] << 8) && a[1] != c->bytes[1])) {
		return AOC_ANSWER_OTHER;
	}
	*status = (int16_t)(a[6] | a[7] << 8);
	return *status < 0 ? AOC_ANSWER_REFUSED : AOC_ANSWER_DONE;
}

#endif /* HAKIOS_AOC_SOUND_CMD_H */
