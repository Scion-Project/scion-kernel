/*
 * SPDX-License-Identifier: MIT-0
 * session: a conversation with the Pixel 10's GNSS chip from its first byte to its fixes: CHPP brought up, the chip's
 * service found and opened, positions asked for once a second for as long as they are wanted, and each navigation message
 * turned into a fix. When the chip starts over in the middle of it (a CHPP reset), so does this, on its own.
 *
 * No clock, no device and no thread: the owner hands in bytes and says when time has passed. Everything said through
 * log() is states and counts, never where the phone is.
 */
#ifndef KEPLER_SESSION_H
#define KEPLER_SESSION_H

#include "betp.h"
#include "chpp.h"
#include "osp.h"

enum kepler_state {
	KEPLER_OFF,
	KEPLER_LINKING,                 /* the reset asked for */
	KEPLER_FINDING,                 /* which services the chip has */
	KEPLER_OPENING,
	KEPLER_READY,                   /* open; positions come when they are wanted */
	KEPLER_FAILED,                  /* kepler_begin() again, later */
};
enum { KEPLER_ASK_MS = 2000, KEPLER_ASKS = 3, KEPLER_PERIOD_MS = 1000 };

struct kepler_ops {
	void (*wire)(void *ctx, const uint8_t *b, size_t n);
	void (*fix)(void *ctx, const struct gw_fix *f);
	void (*log)(void *ctx, const char *line);
	uint64_t (*now_ns)(void *ctx);
};

struct kepler_counts {
	unsigned messages, broken;      /* datagrams from the service that hold messages, and that do not */
	unsigned nav, fixes, not_measured, nonsense;
	unsigned used, in_view, coming; /* satellites: in the last navigation message, listed last, being listed */
	double best_cn0;                /* since the search began */
};

struct kepler {
	const struct kepler_ops *ops;
	void *ctx;
	struct chpp chpp;
	enum kepler_state state;
	uint8_t handle, transaction, asks;
	uint64_t asked_ms;
	bool wanted, asked_for;         /* positions; and whether the chip has been told */
	struct kepler_counts n;
};

void kepler_begin(struct kepler *k, const struct kepler_ops *ops, void *ctx);
void kepler_bytes(struct kepler *k, const uint8_t *b, size_t n);
void kepler_tick(struct kepler *k);             /* at least every 100 ms or so */
void kepler_search(struct kepler *k, bool on);  /* also before it is READY: then it starts as soon as it is */
const char *kepler_state_name(enum kepler_state s);

#endif
