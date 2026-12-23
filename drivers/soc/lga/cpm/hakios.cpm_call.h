/*
 * One request to the Tensor G5's CPM and its response, over the pair of mailbox blocks, in plain C with no kernel
 * headers, so that tools/lga_cpm_test.c runs it against a model of the CPM on a computer (tools/lga-cpm-test.sh). It
 * polls: no interrupt is needed, so it works before the kernel has any. One request at a time; the includer holds
 * a lock around a call. Every wait is bounded and every failure is a sentence.
 *
 *   cpm_start()   the queue protocol started over (the message whose first word is 0x100, one-way), after which both
 *                 sides count their slots from 0 and the sequence numbers from 1. Without it the two sides may
 *                 disagree about the next slot, whatever ran before this kernel
 *   cpm_call()    a request sent, its acknowledge awaited, then its response: the one with this request's token from
 *                 the service asked. Anything else that arrives meanwhile is kept if it is the CPM's own message
 *                 (the end of a power-up: cpm_event()) and counted and dropped if not
 *   cpm_event()   the next message the CPM sent on its own, from what cpm_call() kept or from the mailbox
 *
 * The protocol is hakios.cpm_msg.h's and the mailbox hakios.mba_q.h's; both say where their facts are from. How the
 * two fit together (a start-over first, the token per request, the response on the second block) is read from
 * drivers/soc/google/goog-mba-cpm-iface.c of the same source (GPL-2.0), no code taken. Not yet run against a CPM.
 */
#ifndef _HAKIOS_CPM_CALL_H_
#define _HAKIOS_CPM_CALL_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "hakios.cpm_msg.h"
#include "hakios.mba_q.h"

#define CPM_KEPT                4               /* of the CPM's own messages, while a response is awaited */
#define CPM_POLL_US             100

struct cpm_client {
	struct mba_q req, resp;                 /* the block requests go out through, the block the CPM answers through */
	void (*wait_us)(void *ctx, uint32_t us);        /* between two polls */
	void *ctx;
	uint8_t seq, token;
	bool started;
	uint32_t kept[CPM_KEPT][CPM_MSG_WORDS];
	uint32_t nkept;
	uint32_t dropped;                       /* messages that were neither the response awaited nor the CPM's own */
	uint32_t caps;                          /* times the CPM said it changed the CPU's highest clocks by itself */
};

/*
 * When the chip is hot the CPM sends notices to this side's thermal number without being asked, some 200 a minute under load:
 * type 1 a highest clock for the GPU or TPU, 2 a thermistor, 3 that it changed the CPU clusters' highest clocks (facts from
 * omamobile's GPL-2.0 kernel, which has run on a Tensor G5 phone; no code taken). Nobody here waits for one, so they are counted
 * and go no further: kept, they would push out the end of a power-up.
 */
static inline bool
cpm_thermal_notice(struct cpm_client *c, const uint32_t msg[CPM_MSG_WORDS])
{
	if ((msg[0] & CPM_HDR_VALID) == 0 || CPM_HDR_TYPE(msg[0]) == CPM_TYPE_RESPONSE || CPM_HDR_DST(msg[0]) != CPM_AP_THERMAL) {
		return false;
	}
	c->caps += (msg[1] & 0xff) == CPM_THERMAL_NOTICE_CPU;
	return true;
}

static inline bool
cpm_poll_ack(struct cpm_client *c, uint32_t polls)
{
	for (uint32_t i = 0; i < polls; i++) {
		if (mba_q_acked(&c->req)) {
			return true;
		}
		c->wait_us(c->ctx, CPM_POLL_US);
	}
	return false;
}

/* NULL when the protocol has been started over, else why not */
static inline const char *
cpm_start(struct cpm_client *c, uint32_t polls)
{
	const uint32_t init[CPM_MSG_WORDS] = { CPM_INIT_PROTO, 0, 0, 0 };
	c->started = false;
	if (c->req.words != CPM_MSG_WORDS || c->resp.words != CPM_MSG_WORDS || !mba_q_ok(&c->req) || !mba_q_ok(&c->resp)) {
		return "the mailboxes are not two queues of four-word messages";
	}
	mba_q_open(&c->req);
	mba_q_open(&c->resp);
	(void)mba_q_acked(&c->req);             /* an acknowledge left from before is not this message's */
	mba_q_restart(&c->req);                 /* the start-over message is looked for in slot 0, wherever the count was */
	if (!mba_q_send(&c->req, init)) {
		return "the start-over message could not be sent";
	}
	if (!cpm_poll_ack(c, polls)) {
		return "the CPM did not acknowledge the start-over message";
	}
	mba_q_restart(&c->req);
	mba_q_restart(&c->resp);
	c->seq = CPM_SEQ_FIRST;
	c->nkept = 0;                           /* the token runs on: an answer from before the start is not the next one's */
	c->started = true;
	return NULL;
}

/*
 * NULL and the response's payload in reply[3], else why not. `src` is this side's service (CPM_AP_NONE, or
 * CPM_AP_POWER for what the CPM reports the end of), `dst` the CPM's. A failure of the transport (no acknowledge, no
 * response, the CPM starting over) leaves the client not started: the next call fails until cpm_start() has run again.
 */
static inline const char *
cpm_call(struct cpm_client *c, uint8_t src, uint8_t dst, const uint32_t p[CPM_PAYLOAD_WORDS], uint32_t reply[CPM_PAYLOAD_WORDS],
    uint32_t polls)
{
	uint32_t req[CPM_MSG_WORDS], msg[CPM_MSG_WORDS];
	if (!c->started) {
		return "the CPM's mailbox has not been started";
	}
	cpm_request(req, src, dst, c->seq, c->token, p[0], p[1], p[2]);
	c->seq = cpm_seq_next(c->seq);
	c->token = (uint8_t)((c->token + 1) % CPM_TOKENS);
	(void)mba_q_acked(&c->req);
	if (!mba_q_send(&c->req, req)) {
		c->started = false;
		return "the request could not be sent";
	}
	if (!cpm_poll_ack(c, polls)) {
		c->started = false;
		return "the CPM did not acknowledge the request";
	}
	for (uint32_t i = 0; i < polls; i++) {
		if (!mba_q_recv(&c->resp, msg)) {
			c->wait_us(c->ctx, CPM_POLL_US);
			continue;
		}
		if (cpm_reply_error(req, msg) == NULL) {
			memcpy(reply, &msg[1], CPM_PAYLOAD_WORDS * sizeof(uint32_t));
			return NULL;
		}
		if (msg[0] == CPM_INIT_PROTO) {
			c->started = false;
			return "the CPM started the queue protocol over";
		}
		if (cpm_thermal_notice(c, msg)) {
			continue;
		}
		if ((msg[0] & CPM_HDR_VALID) && CPM_HDR_TYPE(msg[0]) != CPM_TYPE_RESPONSE && c->nkept < CPM_KEPT) {
			memcpy(c->kept[c->nkept++], msg, sizeof(msg));
		} else {
			c->dropped++;           /* a response nobody waits for, or more of the CPM's own than are kept */
		}
	}
	c->started = false;
	return "no response from the CPM";
}

/* the next message the CPM sent on its own (one-way or a request) into msg[4]; false when the polls run out */
static inline bool
cpm_event(struct cpm_client *c, uint32_t msg[CPM_MSG_WORDS], uint32_t polls)
{
	if (c->nkept) {
		memcpy(msg, c->kept[0], CPM_MSG_WORDS * sizeof(uint32_t));
		c->nkept--;
		memmove(c->kept[0], c->kept[1], c->nkept * sizeof(c->kept[0]));
		return true;
	}
	for (uint32_t i = 0; c->started && i < polls; i++) {
		if (!mba_q_recv(&c->resp, msg)) {
			c->wait_us(c->ctx, CPM_POLL_US);
			continue;
		}
		if (cpm_thermal_notice(c, msg)) {
			continue;               /* uses up a poll: a stream of them does not keep the caller here */
		}
		if ((msg[0] & CPM_HDR_VALID) && CPM_HDR_TYPE(msg[0]) != CPM_TYPE_RESPONSE) {
			return true;
		}
		if (msg[0] == CPM_INIT_PROTO) {
			c->started = false;
			return false;
		}
		c->dropped++;
	}
	return false;
}

#endif /* _HAKIOS_CPM_CALL_H_ */
