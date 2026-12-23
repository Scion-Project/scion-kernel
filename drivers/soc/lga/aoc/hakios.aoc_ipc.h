/* SPDX-License-Identifier: MIT-0 */
/*
 * The shared memory between the AoC's firmware and this kernel: what the firmware says it has (its services), and messages
 * in both directions. Plain C with no kernel headers, so that tools/lga_aoc_test.c runs it against a made-up AoC on a
 * computer (tools/lga-aoc-test.sh). The includer holds a lock around a direction of a service.
 *
 * All of it is written by the other side, so every place and length is looked at once (aoc_ipc_service) and kept, and the
 * four counters of a direction are looked at every time: whatever the firmware writes, nothing outside the shared memory is
 * read or written.
 *
 *   the control block   140 bytes at the start: a magic once the firmware runs, its version, where the services are
 *   a service           92 bytes: a name, flags, then two directions of 28 bytes, the AoC's to us and ours to it
 *   a direction         where its data is, the size of a slot, how many slots, two counters (sent, received) and two places
 *                       (to write, to read). Its sender moves the first of each pair, its receiver the second
 *   a queue             slots, each with 8 bytes before the message (its length, then zeros); the slot is the counter
 *                       modulo their number. The places are counted up too, as Google's driver does, and mean nothing
 *   a ring              one slot: a stream of bytes, the counters in bytes, the places inside it
 *
 * Sources, read for the facts, no code taken: aoc_ipc_core.c, aoc_ipc_core.h, aoc_ipc_core_internal.h, aoc.c (GPL-2.0, as
 * hakios.aoc_image.h says). Not yet run against the real firmware.
 */
#ifndef _HAKIOS_AOC_IPC_H_
#define _HAKIOS_AOC_IPC_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* what was written before this is there before what is written after it, also for the AoC, which shares no cache with us */
#ifdef __arm64__
#define AOC_ORDER()             __asm__ volatile ("dsb sy" ::: "memory")
#else
#define AOC_ORDER()             __atomic_thread_fence(__ATOMIC_SEQ_CST)
#endif

#define AOC_IPC_MAGIC           0xa0c00a0cu
#define AOC_CONTROL_BYTES       140u
#define AOC_SERVICE_BYTES       92u
#define AOC_SERVICES_MOST       200u
#define AOC_NAME                32u
#define AOC_SLOT_HEADER         8u
#define AOC_BELLS               20u             /* the doorbells there are, one a mailbox block */
#define AOC_BELL_CRASH          19u             /* the last says that the firmware has crashed */

struct aoc_ipc {
	volatile uint8_t *at;
	uint32_t size;
};

struct aoc_control {
	uint32_t firmware, hardware;
	uint32_t services, stride, table;       /* how many, the bytes of one, where they are */
	char name[48];
	uint64_t clock_offset;
};

struct aoc_way {                                /* one direction of a service */
	uint32_t counters;                      /* where its counters are */
	uint32_t data, size, slots;             /* size: of a slot with its header, or of the ring */
	bool ring;
};

struct aoc_service {
	char name[AOC_NAME];
	bool ring, push;                        /* push: a ring whose sender rings the bell */
	uint8_t bell_out, bell_in;              /* the doorbell it hears, the one it rings */
	struct aoc_way from, to;
};

static inline uint32_t
aoc_ipc_get(const struct aoc_ipc *m, uint32_t at)
{
	return *(volatile uint32_t *)(m->at + at);
}

static inline void
aoc_ipc_put(const struct aoc_ipc *m, uint32_t at, uint32_t v)
{
	*(volatile uint32_t *)(m->at + at) = v;
}

static inline bool
aoc_ipc_has(const struct aoc_ipc *m, uint32_t at, uint64_t bytes)
{
	return at <= m->size && bytes <= m->size - at;
}

/* whole words where both sides allow it: the memory is not cached, and a byte at a time is slow */
static inline void
aoc_ipc_out(const struct aoc_ipc *m, uint32_t at, const uint8_t *from, uint32_t n)
{
	uint32_t w;

	for (; n > 0 && at % 4 != 0; n--) {
		m->at[at++] = *from++;
	}
	for (; n >= 4; n -= 4, at += 4, from += 4) {
		memcpy(&w, from, 4);
		aoc_ipc_put(m, at, w);
	}
	for (; n > 0; n--) {
		m->at[at++] = *from++;
	}
}

static inline void
aoc_ipc_in(const struct aoc_ipc *m, uint32_t at, uint8_t *to, uint32_t n)
{
	uint32_t w;

	for (; n > 0 && at % 4 != 0; n--) {
		*to++ = m->at[at++];
	}
	for (; n >= 4; n -= 4, at += 4, to += 4) {
		w = aoc_ipc_get(m, at);
		memcpy(to, &w, 4);
	}
	for (; n > 0; n--) {
		*to++ = m->at[at++];
	}
}

static inline void
aoc_ipc_zero(const struct aoc_ipc *m, uint32_t at, uint32_t n)
{
	for (; n > 0 && at % 4 != 0; n--) {
		m->at[at++] = 0;
	}
	for (; n >= 4; n -= 4, at += 4) {
		aoc_ipc_put(m, at, 0);
	}
	for (; n > 0; n--) {
		m->at[at++] = 0;
	}
}

static inline bool
aoc_ipc_runs(const struct aoc_ipc *m)
{
	return aoc_ipc_get(m, 0) == AOC_IPC_MAGIC;
}

/* NULL and what the firmware says of itself, else why it cannot be believed */
static inline const char *
aoc_ipc_control(const struct aoc_ipc *m, struct aoc_control *c)
{
	uint32_t clock[2];

	memset(c, 0, sizeof(*c));
	if (m->size < AOC_CONTROL_BYTES || !aoc_ipc_runs(m)) {
		return "the firmware is not running";
	}
	AOC_ORDER();
	c->firmware = aoc_ipc_get(m, 4);
	c->hardware = aoc_ipc_get(m, 8);
	c->services = aoc_ipc_get(m, 24);
	c->stride = aoc_ipc_get(m, 28);
	c->table = aoc_ipc_get(m, 32);
	aoc_ipc_in(m, 36, (uint8_t *)c->name, sizeof(c->name));
	c->name[sizeof(c->name) - 1] = 0;
	for (uint32_t i = 0; c->name[i] != 0; i++) {
		c->name[i] = c->name[i] >= 0x20 && c->name[i] <= 0x7e ? c->name[i] : '?';
	}
	clock[0] = aoc_ipc_get(m, 132);
	clock[1] = aoc_ipc_get(m, 136);
	c->clock_offset = (uint64_t)clock[1] << 32 | clock[0];
	if (c->services == 0 || c->services > AOC_SERVICES_MOST) {
		return "a number of services no firmware has";
	}
	if (c->stride < AOC_SERVICE_BYTES || c->stride > 4096 || c->stride % 4 != 0 || c->table % 4 != 0 || c->table < AOC_CONTROL_BYTES ||
	    !aoc_ipc_has(m, c->table, (uint64_t)c->services * c->stride)) {
		return "services outside the shared memory";
	}
	return NULL;
}

static inline const char *
aoc_ipc_way(const struct aoc_ipc *m, uint32_t at, bool ring, struct aoc_way *w)
{
	w->ring = ring;
	w->counters = at + 12;
	w->data = aoc_ipc_get(m, at);
	w->size = aoc_ipc_get(m, at + 4);
	w->slots = aoc_ipc_get(m, at + 8);
	if (w->slots == 0 || w->size == 0) {
		w->slots = w->size = 0;                 /* a direction it does not have */
		return NULL;
	}
	if (ring ? w->slots != 1 : (w->size <= AOC_SLOT_HEADER || w->slots > 0x10000 || w->size % 4 != 0 || w->data % 4 != 0)) {
		return "slots that cannot be";
	}
	return w->data < AOC_CONTROL_BYTES || !aoc_ipc_has(m, w->data, (uint64_t)w->slots * w->size) ? "data outside the shared memory" : NULL;
}

/* the service of a number: NULL and *s, else what is wrong with it */
static inline const char *
aoc_ipc_service(const struct aoc_ipc *m, const struct aoc_control *c, uint32_t number, struct aoc_service *s)
{
	uint32_t at = c->table + number * c->stride, flags, kind, n;
	const char *why;

	memset(s, 0, sizeof(*s));
	if (number >= c->services) {
		return "no such service";
	}
	aoc_ipc_in(m, at, (uint8_t *)s->name, AOC_NAME);
	for (n = 0; n < AOC_NAME && s->name[n] != 0; n++) {
		if (s->name[n] < 0x20 || s->name[n] > 0x7e) {
			s->name[0] = 0;
			return "a name that is not text";
		}
	}
	if (n == 0 || n == AOC_NAME) {
		s->name[0] = 0;
		return "a name without a letter, or without an end";
	}
	flags = aoc_ipc_get(m, at + 32);
	kind = (flags >> 16) & 7;                       /* 0 a queue, 1 a ring; 2, memory alone, is not used here */
	if (kind > 1) {
		return "a kind of service this kernel does not use";
	}
	s->ring = kind == 1;
	s->push = s->ring && (flags & 0x01000000u) != 0;
	/* the bell this side rings: in one of two places, by the firmware's age */
	n = (flags >> 19) & 0x1f;
	n = n != 0 ? n : flags & 0xff;
	if (n >= AOC_BELLS) {
		return "a doorbell there is not";
	}
	s->bell_out = (uint8_t)n;
	/* ... and the one that is rung here: the same, unless it says another */
	n = (flags & 0x10000000u) != 0 ? (flags >> 8) & 0xff : 0xff;
	s->bell_in = n == 0xff ? s->bell_out : (uint8_t)n;
	if (s->bell_in >= AOC_BELLS) {
		return "a doorbell there is not";
	}
	why = aoc_ipc_way(m, at + 36, s->ring, &s->from);
	why = why != NULL ? why : aoc_ipc_way(m, at + 64, s->ring, &s->to);
	return why != NULL ? why : s->from.slots == 0 && s->to.slots == 0 ? "a service without a direction" : NULL;
}

/* counters of a direction, from w->counters */
#define AOC_SENT                0u
#define AOC_TAKEN               4u
#define AOC_PLACE_SENT          8u
#define AOC_PLACE_TAKEN         12u

/* how much a direction holds, in bytes of a ring or messages of a queue */
static inline uint32_t
aoc_way_room(const struct aoc_way *w)
{
	return w->ring ? w->size : w->slots;
}

/* ... and how much of it has been sent and not taken. More than fits: the two counters make no sense together */
static inline uint32_t
aoc_way_waiting(const struct aoc_ipc *m, const struct aoc_way *w)
{
	return w->slots == 0 ? 0 : aoc_ipc_get(m, w->counters + AOC_SENT) - aoc_ipc_get(m, w->counters + AOC_TAKEN);
}

static inline void
aoc_way_step(const struct aoc_ipc *m, const struct aoc_way *w, uint32_t counter, uint32_t by)
{
	uint32_t place = aoc_ipc_get(m, w->counters + counter + AOC_PLACE_SENT) % w->size;

	aoc_ipc_put(m, w->counters + counter + AOC_PLACE_SENT, (uint32_t)(((uint64_t)place + by) % w->size));
	aoc_ipc_put(m, w->counters + counter, aoc_ipc_get(m, w->counters + counter) + by);
	AOC_ORDER();
}

/* a stream's bytes to or from its place, over its end */
static inline void
aoc_ring_copy(const struct aoc_ipc *m, const struct aoc_way *w, uint32_t counter, uint8_t *in, const uint8_t *out, uint32_t n)
{
	uint32_t place = aoc_ipc_get(m, w->counters + counter + AOC_PLACE_SENT) % w->size;
	uint32_t first = n < w->size - place ? n : w->size - place;

	if (in != NULL) {
		aoc_ipc_in(m, w->data + place, in, first);
		aoc_ipc_in(m, w->data, in + first, n - first);
	} else {
		aoc_ipc_out(m, w->data + place, out, first);
		aoc_ipc_out(m, w->data, out + first, n - first);
	}
}

/*
 * n bytes sent, whole or not at all. NULL when it was done or there was no room (*done says which), else why it never can
 * be. The includer rings the bell after it.
 */
static inline const char *
aoc_way_send(const struct aoc_ipc *m, const struct aoc_way *w, const uint8_t *bytes, uint32_t n, bool *done)
{
	uint32_t room = aoc_way_room(w), waiting = aoc_way_waiting(m, w), at;

	*done = false;
	if (w->slots == 0) {
		return "the service takes nothing";
	}
	if (n == 0 || n > (w->ring ? w->size : w->size - AOC_SLOT_HEADER) || (!w->ring && n > 0xffff)) {
		return "nothing to send, or more than the service takes at once";
	}
	if (waiting > room) {
		return "the counters of the shared memory make no sense";
	}
	if (w->ring ? n > room - waiting : waiting == room) {
		return NULL;
	}
	if (w->ring) {
		aoc_ring_copy(m, w, AOC_SENT, NULL, bytes, n);
	} else {
		at = w->data + aoc_ipc_get(m, w->counters + AOC_SENT) % w->slots * w->size;
		aoc_ipc_out(m, at + AOC_SLOT_HEADER, bytes, n);
		aoc_ipc_put(m, at, n);
		aoc_ipc_put(m, at + 4, 0);
	}
	AOC_ORDER();
	aoc_way_step(m, w, AOC_SENT, w->ring ? n : 1);
	*done = true;
	return NULL;
}

/* everything that waits thrown away */
static inline void
aoc_way_drop(const struct aoc_ipc *m, const struct aoc_way *w)
{
	if (w->slots != 0) {
		aoc_way_step(m, w, AOC_TAKEN, aoc_way_waiting(m, w));
	}
}

/* what waits, up to `room` bytes, or one message; *n 0: nothing. A message or a counter that cannot be is thrown away */
static inline const char *
aoc_way_receive(const struct aoc_ipc *m, const struct aoc_way *w, uint8_t *to, uint32_t room, uint32_t *n)
{
	uint32_t waiting = aoc_way_waiting(m, w), at, length;

	*n = 0;
	if (w->slots == 0) {
		return "the service says nothing";
	}
	if (waiting > aoc_way_room(w)) {
		aoc_way_drop(m, w);
		return "more came than there was room for: some is lost";
	}
	if (waiting == 0 || room == 0) {
		return NULL;
	}
	AOC_ORDER();
	if (w->ring) {
		length = waiting < room ? waiting : room;
		aoc_ring_copy(m, w, AOC_TAKEN, to, NULL, length);
	} else {
		at = w->data + aoc_ipc_get(m, w->counters + AOC_TAKEN) % w->slots * w->size;
		length = aoc_ipc_get(m, at) & 0xffff;
		if (length > w->size - AOC_SLOT_HEADER || length > room) {
			aoc_way_step(m, w, AOC_TAKEN, 1);
			return "a message longer than there is room for";
		}
		aoc_ipc_in(m, at + AOC_SLOT_HEADER, to, length);
	}
	AOC_ORDER();
	aoc_way_step(m, w, AOC_TAKEN, w->ring ? length : 1);
	*n = length;
	return NULL;
}

#endif /* _HAKIOS_AOC_IPC_H_ */
