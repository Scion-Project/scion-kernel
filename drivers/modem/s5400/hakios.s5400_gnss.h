/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.s5400_gnss.h: how the GPS chip gets its firmware: it is inside the modem, which holds its reset, copies the image from
 * the shared memory into it and lets it run, asked on a channel of its own. The questions one after the other and what each
 * answer has to be: plain C over bytes, no kernel; the caller sends, waits and has the image in place. Host test:
 * tools/modem/s5400-codec-test.sh. The wire after that is drivers/gnss/kepler's.
 *
 * The facts are from a separate reader's page on the phone's own files (docs/pixel10-modem.md, docs/pixel10-gnss.md).
 */
#ifndef HAKIOS_S5400_GNSS_H
#define HAKIOS_S5400_GNSS_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define S5400_GNSS_MESSAGE      14u
#define S5400_GNSS_ANSWER_MS    2000
#define S5400_GNSS_AGAIN_MS     50              /* the first question, until it is answered well ... */
#define S5400_GNSS_FOR_MS       60000           /* ... for this long */
#define S5400_GNSS_RUNS         0x60000001u     /* where the image starts, as its processor sees it; the same word says it runs */

enum {
	S5400_GNSS_COUNT = 1,                   /* how often it was started */
	S5400_GNSS_POWER = 2, S5400_GNSS_HOLD = 3, S5400_GNSS_LET_GO = 4,
	S5400_GNSS_LOAD = 5,                    /* to: in the chip, from: in the shared memory's part for it, size */
	S5400_GNSS_FAULT = 6,                   /* not an answer: the chip has crashed */
	S5400_GNSS_ASK = 9,                     /* of its boot loader: flags, command, two values */
};

enum s5400_gnss_at { S5400_G_COUNT, S5400_G_RUNS, S5400_G_POWER, S5400_G_QUIET, S5400_G_HOLD, S5400_G_LET_GO, S5400_G_LOAD, S5400_G_RUN,
	S5400_G_DONE };

struct s5400_gnss {
	uint8_t at;                             /* enum s5400_gnss_at: what is asked now */
	uint32_t image;                         /* its size */
	uint32_t count;
	bool ran;                               /* it ran already: nothing was loaded */
};

static inline void
s5400_gnss_word(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

/* the question to send now, and its length */
static inline uint32_t
s5400_gnss_say(const struct s5400_gnss *g, uint8_t out[S5400_GNSS_MESSAGE])
{
	static const struct {
		uint8_t kind, length;
		uint16_t flags, command;
		uint32_t value;
	} say[] = {
		[S5400_G_COUNT] = { S5400_GNSS_COUNT, 2, 0, 0, 0 },
		[S5400_G_RUNS] = { S5400_GNSS_ASK, 14, 0, 5, 0x40043004 },
		[S5400_G_POWER] = { S5400_GNSS_POWER, 2, 0, 0, 0 },
		[S5400_G_QUIET] = { S5400_GNSS_ASK, 14, 0, 0x102, 0 },
		[S5400_G_HOLD] = { S5400_GNSS_HOLD, 2, 0, 0, 0 },
		[S5400_G_LET_GO] = { S5400_GNSS_LET_GO, 2, 0, 0, 0 },
		[S5400_G_LOAD] = { S5400_GNSS_LOAD, 14, 0, 0, 0 },
		[S5400_G_RUN] = { S5400_GNSS_ASK, 14, 0x20, 2, S5400_GNSS_RUNS },
	};

	if (g->at >= S5400_G_DONE) {
		return 0;
	}
	memset(out, 0, S5400_GNSS_MESSAGE);
	out[0] = say[g->at].kind;
	out[1] = say[g->at].length;
	if (say[g->at].kind == S5400_GNSS_ASK) {
		out[2] = (uint8_t)say[g->at].flags;
		out[4] = (uint8_t)say[g->at].command;
		out[5] = (uint8_t)(say[g->at].command >> 8);
		s5400_gnss_word(out + 6, say[g->at].value);
	} else if (say[g->at].kind == S5400_GNSS_LOAD) {
		s5400_gnss_word(out + 10, g->image);    /* to 0 in the chip, from 0 in its part of the shared memory */
	}
	return say[g->at].length;
}

static inline uint32_t
s5400_gnss_answer_length(const struct s5400_gnss *g)
{
	return g->at == S5400_G_COUNT || g->at == S5400_G_RUNS || g->at == S5400_G_QUIET || g->at == S5400_G_RUN ? 7 : 3;
}

enum s5400_gnss_got { S5400_GNSS_NEXT, S5400_GNSS_SAME, S5400_GNSS_FAILED };

/*
 * The answer to what was asked: n bytes, the first of one or more joined together. NEXT: ask what s5400_gnss_say() says now, or
 * be done; SAME: ask again after a while (the modem is not ready for this yet); FAILED: over, *why says what.
 */
static inline enum s5400_gnss_got
s5400_gnss_heard(struct s5400_gnss *g, const uint8_t *in, uint32_t n, const char **why)
{
	uint8_t kind;
	uint8_t out[S5400_GNSS_MESSAGE];
	uint32_t value;

	*why = NULL;
	if (s5400_gnss_say(g, out) == 0) {
		*why = "nothing was asked";
		return S5400_GNSS_FAILED;
	}
	kind = out[0];
	if (n < s5400_gnss_answer_length(g) || in[0] != kind) {
		*why = n >= 1 && in[0] == S5400_GNSS_FAULT ? "the GPS chip has crashed" : "the modem's answer is another one's";
		return g->at == S5400_G_COUNT ? S5400_GNSS_SAME : S5400_GNSS_FAILED;
	}
	value = n >= 7 ? (uint32_t)in[3] | (uint32_t)in[4] << 8 | (uint32_t)in[5] << 16 | (uint32_t)in[6] << 24 : 0;
	switch (g->at) {
	case S5400_G_COUNT:
		if (in[2] != 0) {
			return S5400_GNSS_SAME;
		}
		g->count = value;
		g->at = S5400_G_RUNS;
		return S5400_GNSS_NEXT;
	case S5400_G_RUNS:
		if (value == S5400_GNSS_RUNS) {
			g->ran = true;
			g->at = S5400_G_DONE;
		} else {
			g->at = g->count == 0 ? S5400_G_POWER : S5400_G_QUIET;
		}
		return S5400_GNSS_NEXT;
	case S5400_G_POWER:
	case S5400_G_QUIET:
		g->at = S5400_G_HOLD;
		return S5400_GNSS_NEXT;
	case S5400_G_HOLD:
	case S5400_G_LET_GO:
		g->at++;
		return S5400_GNSS_NEXT;
	case S5400_G_LOAD:
		if (in[2] != 0) {
			*why = "the modem could not copy the image into the GPS chip";
			return S5400_GNSS_FAILED;
		}
		g->at = S5400_G_RUN;
		return S5400_GNSS_NEXT;
	default:
		if (value != 0) {
			*why = "the GPS chip's boot loader does not start the image";
			return S5400_GNSS_FAILED;
		}
		g->at = S5400_G_DONE;
		return S5400_GNSS_NEXT;
	}
}

#endif /* HAKIOS_S5400_GNSS_H */
