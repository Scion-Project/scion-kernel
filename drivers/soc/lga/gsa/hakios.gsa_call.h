/* SPDX-License-Identifier: MIT-0 */
/*
 * One command to the Tensor G5's security processor and its answer, over its mailbox block, in plain C with no kernel
 * headers, so that tools/lga_gsa_test.c runs it against a model of it on a computer (tools/lga-gsa-test.sh). It polls;
 * one command at a time; the includer holds a lock around a call. Every wait is bounded, every failure is a sentence.
 *
 *   gsa_start()     the mailbox taken over: not while a message in it has not been read, and an answer left in it is
 *                   thrown away
 *   gsa_key_make()  a new long-term key, wrapped by the GSA; it keeps nothing
 *   gsa_key_wrap()  a long-term key wrapped for this boot: what gsa_slot_set() takes
 *   gsa_slot_set()  a key into this kernel's slot. A refusal empties the slot, so that an old key is never used for a new one
 *   gsa_slot_clear() the slot emptied
 *   gsa_aoc_load()  the always-on core's firmware checked: nothing to do with keys, and through a gate of its own
 *
 * The buffer is wiped after every command about a key, whatever came of it. After a failure of the mailbox itself nothing more is
 * sent until the next boot, and the buffer is never used for anything else: the GSA may still write into it.
 */
#ifndef _HAKIOS_GSA_CALL_H_
#define _HAKIOS_GSA_CALL_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "hakios.gsa_aoc.h"
#include "hakios.gsa_msg.h"
#include "hakios.mba_q.h"

#define GSA_POLL_US             100

struct gsa_client {
	struct mba_q box;                       /* one message of 16 words: both directions through one block */
	uint8_t *buffer;                        /* GSA_BUFFER bytes */
	uint64_t buffer_pa;
	/* the caches and the memory made one: before the GSA reads what this side wrote, or after it `wrote` */
	void (*sync)(void *ctx, void *buffer, uint32_t size, bool wrote);
	void (*wait_us)(void *ctx, uint32_t us);
	void *ctx;
	bool started;
	uint32_t dropped;                       /* answers nobody waited for */
};

static inline void
gsa_wipe(struct gsa_client *c)
{
	volatile uint8_t *b = c->buffer;

	for (uint32_t i = 0; i < GSA_BUFFER; i++) {
		b[i] = 0;
	}
	c->sync(c->ctx, c->buffer, GSA_BUFFER, false);
}

/* an answer left from before is not the next command's */
static inline void
gsa_drain(struct gsa_client *c)
{
	uint32_t old[GSA_MSG_WORDS];

	if (mba_q_recv(&c->box, old)) {
		c->dropped++;
	}
	(void)mba_q_acked(&c->box);
}

/* NULL when commands can be sent, else why not */
static inline const char *
gsa_start(struct gsa_client *c)
{
	c->started = false;
	if (c->box.words != GSA_MSG_WORDS || c->box.slots != 1 || !mba_q_ok(&c->box)) {
		return "the mailbox does not hold one message of 16 words";
	}
	if (c->box.rd32(c->box.ctx, MBA_OUTSTANDING) != 0) {
		return "a message in the mailbox has not been read yet";
	}
	mba_q_open(&c->box);
	gsa_drain(c);
	gsa_wipe(c);
	c->started = true;
	return NULL;
}

/*
 * The transport alone: the message out, its acknowledge, the answer; a failure ends the client. `why`: what the gate of this
 * kind of message says of it, NULL when it may be sent.
 */
static inline const char *
gsa_exchange(struct gsa_client *c, const char *why, const uint32_t m[GSA_MSG_WORDS], uint32_t answer[GSA_MSG_WORDS], uint32_t polls)
{
	bool acked = false;

	if (!c->started) {
		return "the security processor's mailbox is not started, or failed earlier";
	}
	if (why != NULL) {
		return why;                     /* never sent */
	}
	gsa_drain(c);
	c->started = false;
	if (!mba_q_send(&c->box, m)) {
		return "the message could not be sent";
	}
	for (uint32_t i = 0; i < polls; i++) {
		acked = acked || mba_q_acked(&c->box);
		if (acked && mba_q_recv(&c->box, answer)) {
			c->started = true;
			return NULL;
		}
		c->wait_us(c->ctx, GSA_POLL_US);
	}
	return acked ? "the security processor took the message and did not answer" : "the security processor did not take the message";
}

static inline const char *
gsa_command(struct gsa_client *c, uint32_t command, const uint8_t *in, uint32_t in_length, uint8_t *out, uint32_t out_size,
    uint32_t *out_length, uint32_t polls)
{
	uint32_t m[GSA_MSG_WORDS], answer[GSA_MSG_WORDS], length = 0;
	uint8_t any = 0;
	const char *why;

	if (out_length != NULL) {
		*out_length = 0;
	}
	if (in_length > GSA_BUFFER) {
		return "a key longer than the buffer";
	}
	gsa_message(m, command, c->buffer_pa, in_length);
	memset(c->buffer, 0, GSA_BUFFER);
	if (in_length != 0) {
		memcpy(c->buffer, in, in_length);
	}
	c->sync(c->ctx, c->buffer, GSA_BUFFER, false);
	why = gsa_exchange(c, gsa_message_error(m, c->buffer_pa), m, answer, polls);
	if (why == NULL) {
		why = gsa_answer_error(answer, command, &length);
	}
	if (why == NULL && length > out_size) {
		why = "a key longer than there is room for";
	}
	if (why == NULL && length != 0) {
		c->sync(c->ctx, c->buffer, GSA_BUFFER, true);
		for (uint32_t i = 0; i < length; i++) {
			any |= c->buffer[i];
		}
		if (any == 0) {
			why = "the security processor said it was done and the buffer is empty: it does not reach this memory";
		} else {
			memcpy(out, c->buffer, length);
			*out_length = length;
		}
	}
	gsa_wipe(c);
	return why;
}

static inline const char *
gsa_key_make(struct gsa_client *c, uint8_t *key, uint32_t size, uint32_t *length, uint32_t polls)
{
	return gsa_command(c, GSA_CMD_KEY_MAKE, NULL, 0, key, size, length, polls);
}

static inline const char *
gsa_key_wrap(struct gsa_client *c, const uint8_t *key, uint32_t key_length, uint8_t *wrapped, uint32_t size, uint32_t *length,
    uint32_t polls)
{
	return key_length == 0 ? "no key" : gsa_command(c, GSA_CMD_KEY_WRAP, key, key_length, wrapped, size, length, polls);
}

static inline const char *
gsa_slot_clear(struct gsa_client *c, uint32_t polls)
{
	return gsa_command(c, GSA_CMD_SLOT_SET, NULL, 0, NULL, 0, NULL, polls);
}

static inline const char *
gsa_slot_set(struct gsa_client *c, const uint8_t *wrapped, uint32_t length, uint32_t polls)
{
	const char *why;

	if (length == 0) {
		return "no key";                /* (it would empty the slot) */
	}
	why = gsa_command(c, GSA_CMD_SLOT_SET, wrapped, length, NULL, 0, NULL, polls);
	if (why != NULL && c->started) {
		(void)gsa_slot_clear(c, polls);
	}
	return why;
}

/* the always-on core's firmware checked, where it lies: hakios.gsa_aoc.h */
static inline const char *
gsa_aoc_load(struct gsa_client *c, const struct gsa_aoc *image, uint32_t polls)
{
	uint32_t m[GSA_MSG_WORDS], answer[GSA_MSG_WORDS];
	const char *why;

	gsa_aoc_message(m, image);
	why = gsa_exchange(c, gsa_aoc_error(image), m, answer, polls);
	return why != NULL ? why : gsa_aoc_answer_error(answer, image);
}

#endif /* _HAKIOS_GSA_CALL_H_ */
