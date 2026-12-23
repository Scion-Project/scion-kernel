/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.pktproc.h: the rings a Pixel's Samsung modem and the AP pass IP packets through, beside the byte queues of everything
 * else ("pktproc" in the phone's device tree): down, the modem writes a packet into the next buffer and moves `rear`; up, the
 * AP does, and moves `fore`. Plain C over bytes: no kernel; the caller has the state and the memory. Host test:
 * tools/modem/s5400-codec-test.sh.
 *
 * Both have an information block: a word that describes the ring (up: and one the modem writes, how many packets it takes at a
 * time), then five words per queue: where its descriptors are, how many, where its buffers are, fore, rear. Addresses in it are
 * the modem's own (a base of its choosing, `cp_base`, plus the offset in the region). Descriptors are packed queue after queue.
 *
 *   down, mode 1: 16 bytes: u64 with the buffer's address in the low 36 bits, a control byte at 40 (0x80 the first, 0x08 the
 *     last of the ring) and a status byte at 48; u16 length, u16, u16, u8 channel, u8. The AP gives every buffer once and moves
 *     fore over what it has read; the modem moves rear.
 *   up: 32 bytes: u32 data size (20 bits); u32 the whole packet's (20 bits), the same here; u64 address (36 bits); u32 bit 0: the last packet of
 *     a run, set by the AP; u32 the channel in bits 8-15; 8 bytes 0. The modem wants room for 76 bytes of its own, and has them
 *     counted in the size.
 *
 * What the modem writes is never trusted: a ring word past its ring stops the queue, a length past its buffer drops the packet.
 *
 * The facts are from the phone's device tree and Google's published GPL kernel modules (radio/samsung/s5400), read as data;
 * nothing copied. Not run on a phone.
 */
#ifndef HAKIOS_PKTPROC_H
#define HAKIOS_PKTPROC_H

#include <string.h>
#include "hakios.sipc_mem.h"

#define PKT_ADDRESS             ((1ull << 36) - 1)
#define PKT_QUEUES              4u

/* the words of a queue, from the information block's start */
#define PKT_DOWN_QUEUE(i)       (4u + 20u * (i))
#define PKT_UP_QUEUE(i)         (8u + 20u * (i))
#define PKT_Q_DESC              0u
#define PKT_Q_COUNT             4u
#define PKT_Q_BUFFERS           8u
#define PKT_Q_FORE              12u
#define PKT_Q_REAR              16u

#define PKT_DOWN_MODE           1u
#define PKT_DOWN_DESC           16u
#define PKT_DOWN_FIRST          (0x80ull << 40)
#define PKT_DOWN_END            (0x08ull << 40)
#define PKT_DOWN_BAD            0x0Cu           /* of the status byte: the modem found a checksum wrong */

#define PKT_UP_DESC             32u
#define PKT_UP_EXTRA            76u
#define PKT_UP_QUOTA            4u              /* the modem's word */
#define PKT_UP_END_IS_AP        0u              /* bit 24 of the first word: 0, the AP marks the last of a run */

/* one queue as laid out; offsets in the region */
struct pkt_ring {
	uint8_t *mem;                           /* the region */
	uint32_t words, desc, count, buffers, stride;
	uint32_t done;                          /* down: read up to here; up: written up to here */
	bool stopped;                           /* the modem's word was past the ring */
	uint32_t bad;
};

/* where the parts of a direction are in the region, from the device tree */
struct pkt_layout {
	uint32_t info, desc, desc_size, buffers, buffers_size, queues;
	uint32_t stride[PKT_QUEUES];            /* a buffer's size, per queue */
	uint32_t largest;                       /* a packet's, as the first word says it */
	uint32_t cp_base;
};

static inline void
pkt_wr64(uint8_t *mem, uint32_t off, uint64_t v)
{
	*(volatile uint64_t *)(void *)(mem + off) = v;
}

/* the rings' shape; false: the layout does not fit itself */
static inline bool
pkt_rings(uint8_t *mem, const struct pkt_layout *l, uint32_t desc_bytes, bool up, struct pkt_ring *ring)
{
	uint32_t share, desc = l->desc;

	if (l->queues == 0 || l->queues > PKT_QUEUES) {
		return false;
	}
	share = l->buffers_size / l->queues;
	for (uint32_t i = 0; i < l->queues; i++) {
		uint32_t count = l->stride[i] == 0 ? 0 : share / l->stride[i];

		if (count < 2 || (uint64_t)desc - l->desc + (uint64_t)count * desc_bytes > l->desc_size) {
			return false;
		}
		ring[i] = (struct pkt_ring){ .mem = mem, .words = l->info + (up ? PKT_UP_QUEUE(i) : PKT_DOWN_QUEUE(i)), .desc = desc,
			.count = count, .buffers = l->buffers + i * share, .stride = l->stride[i] };
		desc += count * desc_bytes;
	}
	return true;
}

static inline void
pkt_queue_words(const struct pkt_layout *l, const struct pkt_ring *r, uint32_t fore)
{
	sipc_mem_wr32(r->mem, r->words + PKT_Q_DESC, l->cp_base + r->desc);
	sipc_mem_wr32(r->mem, r->words + PKT_Q_COUNT, r->count);
	sipc_mem_wr32(r->mem, r->words + PKT_Q_BUFFERS, l->cp_base + r->buffers);
	sipc_mem_wr32(r->mem, r->words + PKT_Q_FORE, fore);
	sipc_mem_wr32(r->mem, r->words + PKT_Q_REAR, 0);
}

/* the n-th buffer given to the modem */
static inline void
pkt_down_give(const struct pkt_ring *r, uint32_t cp_base, uint32_t n)
{
	uint64_t at = (uint64_t)cp_base + r->buffers + (uint64_t)n * r->stride;

	pkt_wr64(r->mem, r->desc + n * PKT_DOWN_DESC, (at & PKT_ADDRESS) | (n == 0 ? PKT_DOWN_FIRST : 0) |
	    (n == r->count - 1 ? PKT_DOWN_END : 0));
	pkt_wr64(r->mem, r->desc + n * PKT_DOWN_DESC + 8, 0);
}

/* the modem said INIT_START: every buffer of the way down given to it */
static inline bool
pkt_down_init(uint8_t *mem, const struct pkt_layout *l, struct pkt_ring ring[PKT_QUEUES])
{
	if (!pkt_rings(mem, l, PKT_DOWN_DESC, false, ring)) {
		return false;
	}
	sipc_mem_wr32(mem, l->info, l->queues | PKT_DOWN_MODE << 4 | (l->queues > 1 ? 1u : 0) << 6 | (l->largest & 0xffff) << 8);
	for (uint32_t i = 0; i < l->queues; i++) {
		const struct pkt_ring *r = &ring[i];

		for (uint32_t n = 0; n < r->count; n++) {
			pkt_down_give(r, l->cp_base, n);
		}
		pkt_queue_words(l, r, r->count - 1);
	}
	return true;
}

/*
 * The next packet of a queue: true with its channel, its length and where in the region it is; 0 bytes: one was there and was
 * dropped (its length or its checksum is wrong). False: nothing there. pkt_down_done() gives the buffer back.
 */
static inline bool
pkt_down_next(struct pkt_ring *r, uint8_t *channel, uint32_t *at, uint32_t *length)
{
	uint32_t rear = sipc_mem_rd32(r->mem, r->words + PKT_Q_REAR), d = r->desc + r->done * PKT_DOWN_DESC;
	uint32_t words[4];

	if (r->stopped || rear >= r->count) {
		r->bad += !r->stopped;
		r->stopped = true;
		return false;
	}
	if (rear == r->done) {
		return false;
	}
	for (uint32_t i = 0; i < 4; i++) {
		words[i] = sipc_mem_rd32(r->mem, d + 4 * i);
	}
	*channel = (uint8_t)(words[3] >> 16);
	*length = words[2] & 0xffff;
	/* the address is the one we gave: where the packet is follows from its number, not from what is written there now */
	*at = r->buffers + r->done * r->stride;
	if (*length > r->stride || ((words[1] >> 16) & PKT_DOWN_BAD) != 0) {
		r->bad++;
		*length = 0;
	}
	return true;
}

/* fore is one behind what is read next, whatever the modem wrote there meanwhile */
static inline void
pkt_down_done(struct pkt_ring *r, uint32_t cp_base, void (*sync)(void))
{
	uint32_t fore = r->done;

	pkt_down_give(r, cp_base, fore);
	if (sync != NULL) {
		sync();
	}
	r->done = r->done + 1 == r->count ? 0 : r->done + 1;
	sipc_mem_wr32(r->mem, r->words + PKT_Q_FORE, fore);
}

/* the modem said PHONE_START: the way up, empty */
static inline bool
pkt_up_init(uint8_t *mem, const struct pkt_layout *l, struct pkt_ring ring[PKT_QUEUES])
{
	if (!pkt_rings(mem, l, PKT_UP_DESC, true, ring)) {
		return false;
	}
	sipc_mem_wr32(mem, l->info, l->queues | (l->largest & 0xffff) << 8 | PKT_UP_END_IS_AP << 24);
	for (uint32_t i = 0; i < l->queues; i++) {
		for (uint32_t n = 0; n < ring[i].count * PKT_UP_DESC; n += 8) {
			pkt_wr64(mem, ring[i].desc + n, 0);
		}
		pkt_queue_words(l, &ring[i], 0);
	}
	return true;
}

/*
 * One packet into a queue, a run of its own, and fore moved past it; sync as in sipc_q_put(). False, with nothing written: too
 * long, no room, or the modem's word makes no sense.
 */
static inline bool
pkt_up_send(struct pkt_ring *r, uint32_t cp_base, uint8_t channel, const uint8_t *packet, uint32_t n, void (*sync)(void))
{
	uint32_t rear = sipc_mem_rd32(r->mem, r->words + PKT_Q_REAR), next = r->done + 1 == r->count ? 0 : r->done + 1;
	uint32_t at = r->buffers + r->done * r->stride, d = r->desc + r->done * PKT_UP_DESC;

	if (r->stopped || rear >= r->count) {
		r->bad += !r->stopped;
		r->stopped = true;
		return false;
	}
	if (next == rear || n == 0 || n + PKT_UP_EXTRA > r->stride) {
		return false;
	}
	for (uint32_t i = 0; i < n; i++) {
		((volatile uint8_t *)r->mem)[at + i] = packet[i];
	}
	sipc_mem_wr32(r->mem, d, n + PKT_UP_EXTRA);
	sipc_mem_wr32(r->mem, d + 4, n + PKT_UP_EXTRA);
	pkt_wr64(r->mem, d + 8, ((uint64_t)cp_base + at) & PKT_ADDRESS);
	sipc_mem_wr32(r->mem, d + 16, 1);
	sipc_mem_wr32(r->mem, d + 20, (uint32_t)channel << 8);
	pkt_wr64(r->mem, d + 24, 0);
	if (sync != NULL) {
		sync();
	}
	r->done = next;
	sipc_mem_wr32(r->mem, r->words + PKT_Q_FORE, next);
	return true;
}

#endif /* HAKIOS_PKTPROC_H */
