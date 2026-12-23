/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.sipc_mem.h: the first words of the memory an AP and a Samsung modem share, and the pairs of byte queues in
 * it ("legacy" in Samsung's device trees): one pair for control messages, one for everything else, each queue a
 * buffer with a head word its writer moves and a tail word its reader moves. The Galaxy S9 and the Pixel 10 lay
 * these words out the same way; where each buffer is and how long differs, and is the driver's to say. Plain C over
 * bytes: no kernel, no state; included by each modem's driver and by the host test (tools/modem/sipc-test.sh).
 *
 * The other side writes this memory too, and may write anything: a head or tail outside its buffer is refused, never
 * followed, and nothing is read or written outside the buffer whatever the words say. One byte of a queue is always
 * left free, so that a full queue is not taken for an empty one.
 *
 * The facts are from the phones' device trees and Samsung's kernel read as data; nothing copied. Owns nothing at run
 * time. Must not: touch registers, allocate, log.
 */
#ifndef HAKIOS_SIPC_MEM_H
#define HAKIOS_SIPC_MEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SIPC_MEM_MAGIC          0
#define SIPC_MEM_ACCESS         4
#define SIPC_MEM_FMT_TX_HEAD    8               /* TX: the AP writes, the modem reads */
#define SIPC_MEM_FMT_TX_TAIL    12
#define SIPC_MEM_FMT_RX_HEAD    16
#define SIPC_MEM_FMT_RX_TAIL    20
#define SIPC_MEM_RAW_TX_HEAD    24
#define SIPC_MEM_RAW_TX_TAIL    28
#define SIPC_MEM_RAW_RX_HEAD    32
#define SIPC_MEM_RAW_RX_TAIL    36
#define SIPC_MAGIC_BOOT         0x424F4F54u     /* the boot loader is on the other side */
#define SIPC_MAGIC_IPC          0xAAu           /* the modem's main image is */

struct sipc_q {
	uint8_t *mem;                           /* the shared memory */
	uint32_t head, tail;                    /* where its two words are */
	uint32_t buf, size;                     /* its buffer */
};

static inline uint32_t
sipc_mem_rd32(const uint8_t *mem, uint32_t off)
{
	return *(const volatile uint32_t *)(const void *)(mem + off);
}

static inline void
sipc_mem_wr32(uint8_t *mem, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(void *)(mem + off) = v;
}

/* the two words read once; false if either is outside the buffer */
static inline bool
sipc_q_words(const struct sipc_q *q, uint32_t *head, uint32_t *tail)
{
	*head = sipc_mem_rd32(q->mem, q->head);
	*tail = sipc_mem_rd32(q->mem, q->tail);
	return q->size != 0 && *head < q->size && *tail < q->size;
}

static inline uint32_t
sipc_q_used(const struct sipc_q *q, uint32_t head, uint32_t tail)
{
	return (head + q->size - tail) % q->size;
}

/*
 * The writer's side: n bytes in, then the head moved. sync, if given, is called between the two (a memory barrier:
 * the other side must not see the head before the bytes). False, with nothing written, if the words are out of
 * range or there is no room.
 */
static inline bool
sipc_q_put(const struct sipc_q *q, const uint8_t *data, uint32_t n, void (*sync)(void))
{
	uint32_t head, tail;
	if (!sipc_q_words(q, &head, &tail) || n >= q->size - sipc_q_used(q, head, tail)) {
		return false;
	}
	for (uint32_t i = 0; i < n; i++) {
		*(volatile uint8_t *)(q->mem + q->buf + (head + i) % q->size) = data[i];
	}
	if (sync != NULL) {
		sync();
	}
	sipc_mem_wr32(q->mem, q->head, (head + n) % q->size);
	return true;
}

/* the reader's look: the first n bytes into out, nothing taken. How many bytes are there; 0 as for sipc_q_get() */
static inline uint32_t
sipc_q_peek(const struct sipc_q *q, uint8_t *out, uint32_t n)
{
	uint32_t head, tail, have;
	if (!sipc_q_words(q, &head, &tail) || (have = sipc_q_used(q, head, tail)) < n || n == 0) {
		return 0;
	}
	for (uint32_t i = 0; i < n; i++) {
		out[i] = *(const volatile uint8_t *)(q->mem + q->buf + (tail + i) % q->size);
	}
	return have;
}

/*
 * The reader's side: how many bytes were there, and the first n of them into out if there were that many. Then the
 * tail is moved past those n, or with `all` past everything that was there (a boot loader says one thing at a time).
 * 0, with nothing taken, if the words are out of range or fewer than n bytes are there.
 */
static inline uint32_t
sipc_q_get(const struct sipc_q *q, uint8_t *out, uint32_t n, bool all)
{
	uint32_t tail = sipc_mem_rd32(q->mem, q->tail), have = sipc_q_peek(q, out, n);
	if (have != 0) {
		sipc_mem_wr32(q->mem, q->tail, (tail + (all ? have : n)) % q->size);
	}
	return have;
}

#endif /* HAKIOS_SIPC_MEM_H */
