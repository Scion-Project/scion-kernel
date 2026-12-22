/* SPDX-License-Identifier: MIT-0 */
/*
 * One of Linux's persistent RAM zones (fs/pstore/ram_core.c: what ramoops keeps a console in), written a byte at a
 * time: the kernel's log left in memory that outlives a restart, for the next system to show (Android:
 * /sys/fs/pstore/console-ramoops-0). The zone is a header of three 32-bit words, "DBGC", start, size, and then the
 * bytes, a ring: while it has not wrapped the bytes are [0, size) and start == size; once it has, size stays the
 * ring's length and start is where the oldest byte is, which is where the next one goes. Linux throws a zone away
 * whose size is over the ring's length or whose start is over its size, so the two words are stored in the order
 * that keeps the header one Linux takes at every instant: a restart may come between any two stores.
 *
 * Plain C over three accessors (the kernel's are stores to the mapped zone; the test's a model that checks the
 * header after every store): tools/pstore-ram-test.sh. No ECC: for a ramoops node without ecc-size.
 *
 * What was there is kept if it is a zone Linux would take (the boot shim's and the loader's lines before the
 * kernel's), and written after; else the zone is started empty.
 */
#ifndef HAKIOS_PSTORE_RAM_H
#define HAKIOS_PSTORE_RAM_H

#include <stdint.h>

#define PSTORE_RAM_SIG          0x43474244u     /* "DBGC" */
#define PSTORE_RAM_HEADER       12u
#define PSTORE_RAM_SIG_AT       0u
#define PSTORE_RAM_START_AT     4u
#define PSTORE_RAM_SIZE_AT      8u
#define PSTORE_RAM_MIN_ZONE     (PSTORE_RAM_HEADER + 16u)

struct pstore_ram {
	uint32_t (*rd32)(void *ctx, uint32_t off);
	void (*wr32)(void *ctx, uint32_t off, uint32_t v);
	void (*wr8)(void *ctx, uint32_t off, uint8_t v);
	void *ctx;
	uint32_t ring;          /* the ring's length: the zone less its header; 0: not open */
	uint32_t at, used;      /* where the next byte goes; how many are there */
};

/* 1 if the header at the zone's start is one Linux would take for a ring of this length */
static inline int
pstore_ram_valid(uint32_t sig, uint32_t start, uint32_t size, uint32_t ring)
{
	return sig == PSTORE_RAM_SIG && size <= ring && start <= size;
}

/* the bytes kept from before (0: the zone was started empty), or -1: too small a zone, not opened */
static inline int64_t
pstore_ram_open(struct pstore_ram *p, uint32_t zone_size)
{
	uint32_t ring, start, size;

	p->ring = 0;
	if (zone_size < PSTORE_RAM_MIN_ZONE) {
		return -1;
	}
	ring = zone_size - PSTORE_RAM_HEADER;
	start = p->rd32(p->ctx, PSTORE_RAM_START_AT);
	size = p->rd32(p->ctx, PSTORE_RAM_SIZE_AT);
	if (pstore_ram_valid(p->rd32(p->ctx, PSTORE_RAM_SIG_AT), start, size, ring)) {
		p->used = size;
		/* a full ring goes on at its oldest byte; one not yet full after its last (whatever its writer put in start) */
		p->at = size == ring ? start % ring : size;
	} else {
		/* nothing to keep: an empty zone, the signature last so that a half-made header is not one */
		p->used = p->at = 0;
		p->wr32(p->ctx, PSTORE_RAM_SIG_AT, 0);
		p->wr32(p->ctx, PSTORE_RAM_START_AT, 0);
		p->wr32(p->ctx, PSTORE_RAM_SIZE_AT, 0);
		p->wr32(p->ctx, PSTORE_RAM_SIG_AT, PSTORE_RAM_SIG);
	}
	p->ring = ring;
	return p->used;
}

static inline void
pstore_ram_putc(struct pstore_ram *p, uint8_t c)
{
	if (p->ring == 0) {
		return;
	}
	p->wr8(p->ctx, PSTORE_RAM_HEADER + p->at, c);
	p->at = p->at + 1 == p->ring ? 0 : p->at + 1;
	if (p->used < p->ring) {
		/* not full yet: size first (start may never be over it) */
		p->used++;
		p->wr32(p->ctx, PSTORE_RAM_SIZE_AT, p->used);
	}
	p->wr32(p->ctx, PSTORE_RAM_START_AT, p->at);
}

#endif /* HAKIOS_PSTORE_RAM_H */
