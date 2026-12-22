/*
 * Google's mailbox block ("MBA") in queue mode, as one side of it: the message registers used as a ring of slots, in
 * plain C with no kernel headers, so that tools/lga_cpm_test.c runs it against a model of the block on a computer
 * (tools/lga-cpm-test.sh). The Tensor G5 has a pair for the CPM: one the application processor sends requests through
 * (8 slots of 4 words), one the CPM answers through (4 slots). The includer gives two functions that read and write a
 * register of one block.
 *
 *   sending    mba_q_send(): the message into the next slot, the slot counted on, the other side's interrupt raised.
 *              mba_q_acked(): the other side has taken what was sent (the ACK bit, cleared here)
 *   receiving  mba_q_recv(): a message is waiting (the MSG bit): read out of the next slot, the slot counted on, the
 *              bit cleared after the copy, as the block's owner does it
 *   starting   mba_q_open(): the block told to acknowledge by itself and to show both events; mba_q_restart(): both
 *              sides count from slot 0 again (after the message that starts the protocol over has been acknowledged)
 *
 * Registers (drivers/mailbox/goog-mba-ctrl.h and .c of the source hakios.cpm_msg.h names; GPL-2.0, read for the
 * facts): +0x0 writing 1 raises the other side's interrupt; +0x4 bit 8 automatic acknowledge, bit 16 the message
 * event, bit 24 the acknowledge event; +0x8 the events (bit 0 message, bit 8 acknowledge, cleared by writing them);
 * +0x10 messages sent and not yet taken; the message registers from +0x100 (version 2 of the block; +0x20 in version
 * 1). Not yet run on a phone.
 */
#ifndef _HAKIOS_MBA_Q_H_
#define _HAKIOS_MBA_Q_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MBA_TRIGGER             0x00
#define MBA_CONFIG              0x04
#define   MBA_CONFIG_AUTO_ACK   (1u << 8)
#define   MBA_CONFIG_MSG        (1u << 16)
#define   MBA_CONFIG_ACK        (1u << 24)
#define MBA_STATUS              0x08
#define   MBA_STATUS_MSG        (1u << 0)
#define   MBA_STATUS_ACK        (1u << 8)
#define MBA_OUTSTANDING         0x10
#define MBA_MSG_V1              0x20
#define MBA_MSG_V2              0x100

#define MBA_Q_MAX_WORDS         16              /* of one message: the CPM's are 4 words, the security processor's 16 */

struct mba_q {
	uint32_t (*rd32)(void *ctx, uint32_t off);
	void (*wr32)(void *ctx, uint32_t off, uint32_t v);
	void *ctx;
	uint32_t msg_off;                       /* MBA_MSG_V1 or MBA_MSG_V2 */
	uint32_t words;                         /* of one message */
	uint32_t slots;                         /* in the block's message registers */
	uint32_t next;                          /* the slot the next message goes into, or comes out of */
};

/* how many messages of `words` fit a block whose message registers are `total_words`; 0 if they do not divide */
static inline uint32_t
mba_q_slots(uint32_t total_words, uint32_t words)
{
	return words && words <= MBA_Q_MAX_WORDS && total_words % words == 0 ? total_words / words : 0;
}

static inline bool
mba_q_ok(const struct mba_q *q)
{
	return q->words && q->words <= MBA_Q_MAX_WORDS && q->slots && q->next < q->slots &&
	       (q->msg_off == MBA_MSG_V1 || q->msg_off == MBA_MSG_V2);
}

static inline void
mba_q_open(const struct mba_q *q)
{
	q->wr32(q->ctx, MBA_CONFIG, q->rd32(q->ctx, MBA_CONFIG) | MBA_CONFIG_AUTO_ACK | MBA_CONFIG_MSG | MBA_CONFIG_ACK);
}

static inline void
mba_q_restart(struct mba_q *q)
{
	q->next = 0;
}

static inline bool
mba_q_send(struct mba_q *q, const uint32_t *msg)
{
	if (!mba_q_ok(q)) {
		return false;
	}
	for (uint32_t i = 0; i < q->words; i++) {
		q->wr32(q->ctx, q->msg_off + 4 * (q->next * q->words + i), msg[i]);
	}
	q->next = (q->next + 1) % q->slots;
	q->wr32(q->ctx, MBA_TRIGGER, 1);
	return true;
}

static inline bool
mba_q_acked(const struct mba_q *q)
{
	if (!(q->rd32(q->ctx, MBA_STATUS) & MBA_STATUS_ACK)) {
		return false;
	}
	q->wr32(q->ctx, MBA_STATUS, MBA_STATUS_ACK);
	return true;
}

static inline bool
mba_q_recv(struct mba_q *q, uint32_t *msg)
{
	if (!mba_q_ok(q) || !(q->rd32(q->ctx, MBA_STATUS) & MBA_STATUS_MSG)) {
		return false;
	}
	for (uint32_t i = 0; i < q->words; i++) {
		msg[i] = q->rd32(q->ctx, q->msg_off + 4 * (q->next * q->words + i));
	}
	q->next = (q->next + 1) % q->slots;
	q->wr32(q->ctx, MBA_STATUS, MBA_STATUS_MSG);
	return true;
}

#endif /* _HAKIOS_MBA_Q_H_ */
