/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.cell_talk.h: what waits between a modem's driver and the one program that has /dev/scion-modem (hakios.cell_dev.c):
 * whole messages each way, and whether the modem is there at all. Plain C, no kernel, no lock: the caller has one. Host test:
 * tools/modem/s5400-test.sh.
 *
 * Whether it is there is told in line with the messages, as one of 8 bytes no modem says: ff, 1 or 0, 0, 0, 8, 0, 0, 0. The first
 * thing a program reads is that. "It is there" a second time means: everything before counts no longer, begin anew. That is also what
 * a program gets that has not read for so long that something had to be thrown away: a gap it is not told of would be worse.
 *
 * Numbers, texts and a PIN go through here: what was taken out is wiped.
 */
#ifndef HAKIOS_CELL_TALK_H
#define HAKIOS_CELL_TALK_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define CELL_TALK_MOST          4096u           /* the longest message, each way */
#define CELL_TALK_FROM          0x10000u        /* what may wait for the program */
#define CELL_TALK_TO            0x4000u         /* ... for the modem */
#define CELL_TALK_MARK          8u

struct cell_ring {
	uint8_t *bytes;
	uint32_t size, head, used;              /* head: the oldest byte. Each message has its length before it, two bytes */
};

struct cell_talk {
	struct cell_ring from, to;              /* the modem */
	bool open, here;
	uint32_t lost;                          /* messages thrown away: nobody read, or longer than one can be */
};

/* the oldest n bytes left out, and wiped */
static inline void
cell_ring_drop(struct cell_ring *r, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		r->bytes[(r->head + i) % r->size] = 0;
	}
	r->head = (r->head + n) % r->size;
	r->used -= n;
}

static inline bool
cell_ring_put(struct cell_ring *r, const uint8_t *m, uint32_t n)
{
	uint32_t at = r->head + r->used;

	if (n == 0 || n > CELL_TALK_MOST || n + 2 > r->size - r->used) {
		return false;
	}
	r->bytes[at % r->size] = (uint8_t)n;
	r->bytes[(at + 1) % r->size] = (uint8_t)(n >> 8);
	for (uint32_t i = 0; i < n; i++) {
		r->bytes[(at + 2 + i) % r->size] = m[i];
	}
	r->used += n + 2;
	return true;
}

/* the length of the oldest message, 0 without one */
static inline uint32_t
cell_ring_next(const struct cell_ring *r)
{
	return r->used == 0 ? 0 : (uint32_t)(r->bytes[r->head] | r->bytes[(r->head + 1) % r->size] << 8);
}

/* it, taken out: its length, or 0 with nothing taken when there is none or it is longer than `most` */
static inline uint32_t
cell_ring_take(struct cell_ring *r, uint8_t *out, uint32_t most)
{
	uint32_t n = cell_ring_next(r);

	if (n == 0 || n > most) {
		return 0;
	}
	for (uint32_t i = 0; i < n; i++) {
		out[i] = r->bytes[(r->head + 2 + i) % r->size];
	}
	cell_ring_drop(r, n + 2);
	return n;
}

/* the mark; there is always room for it: what would be in its way counts no longer once it is read */
static inline void
cell_talk_mark(struct cell_talk *t)
{
	uint8_t mark[CELL_TALK_MARK] = { 0xff, t->here, 0, 0, CELL_TALK_MARK, 0, 0, 0 };

	if (!cell_ring_put(&t->from, mark, sizeof(mark))) {
		cell_ring_drop(&t->from, t->from.used);
		(void)cell_ring_put(&t->from, mark, sizeof(mark));
	}
}

static inline bool
cell_talk_open(struct cell_talk *t)
{
	if (t->open) {
		return false;
	}
	t->open = true;
	cell_talk_mark(t);
	return true;
}

static inline void
cell_talk_close(struct cell_talk *t)
{
	cell_ring_drop(&t->from, t->from.used);
	cell_ring_drop(&t->to, t->to.used);
	t->open = false;
}

/* the modem began to talk (or did so again), or it is gone: what was asked of it before is void. False: nothing new */
static inline bool
cell_talk_here(struct cell_talk *t, bool here)
{
	if (!here && !t->here) {
		return false;
	}
	t->here = here;
	cell_ring_drop(&t->to, t->to.used);
	if (t->open) {
		cell_talk_mark(t);
	}
	return t->open;
}

/* one message of the modem's, for the program; false: not kept */
static inline bool
cell_talk_heard(struct cell_talk *t, const uint8_t *m, uint32_t n)
{
	if (!t->open || !t->here) {
		return false;
	}
	if (n == 0 || n > CELL_TALK_MOST) {
		t->lost++;
		return false;
	}
	if (!cell_ring_put(&t->from, m, n)) {
		t->lost++;
		cell_ring_drop(&t->from, t->from.used);
		cell_talk_mark(t);
		(void)cell_ring_put(&t->from, m, n);
	}
	return true;
}

#endif /* HAKIOS_CELL_TALK_H */
