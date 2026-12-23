// SPDX-License-Identifier: MIT-0
/*
 * drivers/soc/lga/cpm/hakios.cpm_msg.h, hakios.mba_q.h, hakios.cpm_call.h, hakios.cpm_ops.h, hakios.cpm_pmic.h, hakios.cpm_bt_pad.h,
 * hakios.cpm_rail_on.h, hakios.cpm_cam.h and hakios.cpm_thermal.h with hakios.cpm_thermal_set.h and _stock.h on a computer
 * (tools/lga-cpm-test.sh, under the sanitizers): a model of the Tensor G5's CPM behind its two mailbox blocks, which
 * reads each request out of the slot it expects, checks its header and sequence number, and answers as asked: at once,
 * late, never, with another request's token, with a message of its own first, or by starting over. The script then
 * builds this against copies of the headers with one mistake in each, and each must make it fail.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.cpm_bt_pad.h"
#include "hakios.cpm_cam.h"
#include "hakios.cpm_ops.h"
#include "hakios.cpm_pmic.h"
#include "hakios.cpm_rail_on.h"
#include "hakios.cpm_thermal_set.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
IS(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

struct block {
	uint32_t config, status, msg[32];
	uint32_t slots, next;                   /* the model's own count of the slots */
	uint32_t waiting;                       /* messages put in and not yet read (the resp block) */
	int ack_lag;                            /* reads of the status before an acknowledge shows */
};

struct cpm {
	struct block req, resp;
	/* how it behaves */
	bool no_ack, no_response, wrong_token, wrong_service, event_first, start_over_instead, stale_first;
	uint8_t prev_token;
	int power_lag;                          /* > 0: a set answers "started" and the end comes after this many waits */
	uint32_t lpb_state[CPM_LPB_SUBSYSTEMS];
	int32_t lpcm_result;
	uint32_t pmic_status, rail_on[CPM_PMIC_RAILS], pad_direction[64], pad_value[64];
	unsigned pmic_sets;                     /* anything asked of the PMIC that is not one of the three questions */
	bool stuck;                             /* a set is answered and does nothing */
	uint32_t clock_id, clock_hz;            /* the last rate asked for */
	bool clock_on;
	unsigned cam_sets, cam_wrong;           /* sets of the cameras', and those that are not on this file's own list */
	unsigned bt_sets;                       /* ... of those, the level of one of Bluetooth's two lines */
	uint16_t zone_c[16], ntc_share[16];
	int8_t thermal_status;
	int notice_waits;                       /* a notice at every wait */
	int notices;                            /* thermal notices of its own put in before each response, and at each wait */
	int thermal_refuses;                    /* refuse the request after this many good ones; < 0 never */
	uint32_t selector[CPM_PMIC_RAILS];
	unsigned rail_switches;                 /* a supply turned on or off ... */
	uint16_t switched[8];                   /* ... which, in order */
	bool rail_stays_off, rail_refused;
	/* what it saw */
	uint32_t told[256][3];                  /* what the thermal service was told (not asked), in order */
	unsigned ntold;
	uint8_t want_seq;
	unsigned requests, bad_headers, bad_seq, inits, waits;
	uint32_t last[CPM_MSG_WORDS];
	int end_in;                             /* waits until the end of a power switch is reported; 0 none pending */
	uint32_t end_ss, end_event;
};

static void
put(struct cpm *k, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3)
{
	struct block *b = &k->resp;
	uint32_t *m = &b->msg[b->next * CPM_MSG_WORDS];
	m[0] = w0; m[1] = w1; m[2] = w2; m[3] = w3;
	b->next = (b->next + 1) % b->slots;
	b->waiting++;
	b->status |= MBA_STATUS_MSG;
}

static void
cpm_take(struct cpm *k)
{
	struct block *b = &k->req;
	uint32_t *m = &b->msg[b->next * CPM_MSG_WORDS];
	if (k->no_ack) {
		return;
	}
	b->status |= MBA_STATUS_ACK;
	if (b->msg[0] == CPM_INIT_PROTO) {      /* looked for in slot 0, wherever its own count is */
		m = &b->msg[0];
		k->inits++;
		k->req.next = k->resp.next = 0;
		k->resp.waiting = 0;
		k->resp.status &= ~MBA_STATUS_MSG;
		k->want_seq = CPM_SEQ_FIRST;
		m[0] = 0;
		return;
	}
	memcpy(k->last, m, sizeof(k->last));
	b->next = (b->next + 1) % b->slots;
	k->requests++;
	if (!(m[0] & CPM_HDR_VALID) || CPM_HDR_TYPE(m[0]) != CPM_TYPE_REQUEST) {
		k->bad_headers++;
		return;
	}
	if (CPM_HDR_SEQ(m[0]) != k->want_seq) {
		k->bad_seq++;
	}
	k->want_seq = cpm_seq_next(k->want_seq);
	if (k->no_response) {
		return;
	}
	if (k->start_over_instead) {
		put(k, CPM_INIT_PROTO, 0, 0, 0);
		return;
	}
	uint8_t svc = CPM_HDR_DST(m[0]), ap = CPM_HDR_SRC(m[0]), token = CPM_HDR_TOKEN(m[0]);
	for (int i = 0; i < k->notices; i++) {          /* type 3, and one of another kind; by hand from the source */
		put(k, 0x8000156fu, i == 1 ? 1 : 3, 0, 0);
	}
	if (k->event_first) {
		put(k, cpm_hdr(CPM_SVC_LPB, CPM_AP_POWER, 0, 0, CPM_TYPE_ONEWAY), CPM_SS_GPU, CPM_LPB_EVENT_OFF, 0);
	}
	if (k->stale_first) {                   /* the answer to the request before, which it never sent then */
		put(k, cpm_hdr(svc, ap, 0, k->prev_token, CPM_TYPE_RESPONSE), CPM_LPB_OK, 77, 0);
	}
	k->prev_token = token;
	uint32_t hdr = cpm_hdr(k->wrong_service ? 0x33 : svc, ap, 0, k->wrong_token ? (token + 5) & 0xf : token, CPM_TYPE_RESPONSE);
	if (svc == CPM_SVC_LPB && m[1] == CPM_LPB_STATE_GET) {
		put(k, hdr, CPM_LPB_OK, k->lpb_state[m[2] % CPM_LPB_SUBSYSTEMS], 0);
	} else if (svc == CPM_SVC_LPB && m[1] == CPM_LPB_STATE_SET) {
		if (k->power_lag > 0) {
			put(k, hdr, CPM_LPB_OK, m[3] ? CPM_LPB_PWRUP_STARTED : CPM_LPB_PWRDN_STARTED, 0);
			k->end_in = k->power_lag;
			k->end_ss = m[2];
			k->end_event = m[3] ? CPM_LPB_EVENT_ON : CPM_LPB_EVENT_OFF;
		} else if (k->power_lag < 0) {
			put(k, hdr, CPM_LPB_OK, CPM_LPB_FAIL, 0);
		} else {
			k->lpb_state[m[2] % CPM_LPB_SUBSYSTEMS] = m[3] ? 3 : 0;
			put(k, hdr, CPM_LPB_OK, CPM_LPB_OK, 0);
		}
	} else if (svc == CPM_SVC_LPCM) {
		if (m[1] >> 24 == 5) {
			k->clock_id = m[1];
			k->clock_hz = m[2];
		} else {
			k->clock_on = m[1] >> 24 == 0;
		}
		put(k, hdr, (uint32_t)k->lpcm_result, 0, 0);
	} else if (svc == CPM_SVC_PMIC) {
		uint32_t nr = m[1] & 0xffff, v = 0;
		switch (m[1] >> 16) {                   /* target and command, by hand from the sources */
		case 0x0101: v = k->rail_on[nr % CPM_PMIC_RAILS]; break;
		case 0x0103: v = k->selector[nr % CPM_PMIC_RAILS]; break;
		case 0x0301: v = k->pad_direction[nr % 64]; break;
		case 0x0303: v = k->pad_value[nr % 64]; break;
		case 0x0104:                            /* 1.85 V, while it is off */
		case 0x0102:
			if (nr != 76 && m[1] >> 16 == 0x0102) { /* the USB repeater's and the sensors' */
				k->switched[k->rail_switches++ % 8] = (uint16_t)nr;
				if (m[2] != 1 || m[3] != 0) {
					k->pmic_sets++;         /* off, or something else: never asked for */
				}
				if (k->rail_refused) {
					put(k, hdr, 5u << 24 | (m[1] & 0xffffff), 0, 0);
					return;
				}
				if (k->pmic_status == 0 && !k->rail_stays_off) {
					k->rail_on[nr % CPM_PMIC_RAILS] = m[2];
				}
				break;
			}
			k->pmic_sets++;
			k->cam_sets++;
			k->cam_wrong += nr != 76 || (m[1] >> 16 == 0x0104 ? m[2] != 65 || k->rail_on[76] : m[2] > 1 || k->selector[76] != 65);
			if (!k->stuck && nr == 76) {
				*(m[1] >> 16 == 0x0104 ? &k->selector[76] : &k->rail_on[76]) = m[2];
			}
			break;
		case 0x0302:
			k->pmic_sets++;
			k->cam_sets++;
			k->cam_wrong += m[2] != 1;
			k->pad_direction[nr % 64] = m[2];
			break;
		case 0x0304:
			k->pmic_sets++;
			if ((nr == 38 || nr == 39) && m[2] <= 1 && m[3] == 0) {
				k->bt_sets++;
				k->pad_value[nr] = m[2];
			} else if (nr < 64 && !k->stuck) {
				k->cam_sets++;
				k->cam_wrong += k->pad_direction[nr] != 1 || m[2] > 1;
				k->pad_value[nr] = m[2];
			}
			break;
		default: k->pmic_sets++;
		}
		put(k, hdr, k->pmic_status << 24 | (m[1] & 0xffffff), v, 0);
	} else if (svc == 0x15 && ap == 0x6f) {         /* the thermal service, by hand from the sources */
		uint32_t cmd = m[1] & 0xff, which = m[1] >> 16 & 0xff, v = 0;
		int8_t stat = k->thermal_status;
		if (cmd == 1) {
			v = 0xabcd0000u | k->zone_c[which % 16];
		} else if (cmd == 9) {
			v = 0xabcd0000u | k->ntc_share[which % 16];
		} else {
			if (k->thermal_refuses >= 0 && (int)k->ntold == k->thermal_refuses) {
				stat = -17;
			}
			memcpy(k->told[k->ntold++ % 256], &m[1], 3 * sizeof(uint32_t));
		}
		put(k, hdr, (uint32_t)(uint8_t)stat << 24 | (which & 0xff) << 16 | cmd, v, 0);
	} else {
		put(k, hdr, CPM_LPB_FAIL, 0, 0);
	}
}

static uint32_t
blk_rd(void *ctx, uint32_t off)
{
	struct block *b = ctx;
	if (off == MBA_CONFIG) {
		return b->config;
	}
	if (off == MBA_STATUS) {
		if ((b->status & MBA_STATUS_ACK) && b->ack_lag > 0) {
			b->ack_lag--;
			return b->status & ~MBA_STATUS_ACK;
		}
		return b->status;
	}
	if (off >= MBA_MSG_V2 && off < MBA_MSG_V2 + 4 * b->slots * CPM_MSG_WORDS) {
		return b->msg[(off - MBA_MSG_V2) / 4];
	}
	return 0;
}

static struct cpm *the_cpm;

static void
blk_wr(void *ctx, uint32_t off, uint32_t v)
{
	struct block *b = ctx;
	if (off == MBA_CONFIG) {
		b->config = v;
	} else if (off == MBA_STATUS) {
		if (v & MBA_STATUS_ACK) {
			b->status &= ~MBA_STATUS_ACK;
		}
		if ((v & MBA_STATUS_MSG) && b->waiting) {
			b->waiting--;
			if (!b->waiting) {
				b->status &= ~MBA_STATUS_MSG;
			}
		}
	} else if (off >= MBA_MSG_V2 && off < MBA_MSG_V2 + 4 * b->slots * CPM_MSG_WORDS) {
		b->msg[(off - MBA_MSG_V2) / 4] = v;
	} else if (off == MBA_TRIGGER && v == 1 && b == &the_cpm->req) {
		cpm_take(the_cpm);
	}
}

static void
wait_us(void *ctx, uint32_t us)
{
	struct cpm *k = ctx;
	(void)us;
	k->waits++;
	if (k->notice_waits && k->resp.waiting == 0) {
		put(k, 0x8000156fu, 3, 0, 0);
	}
	if (k->end_in > 0 && --k->end_in == 0) {
		k->lpb_state[k->end_ss % CPM_LPB_SUBSYSTEMS] = k->end_event == CPM_LPB_EVENT_ON ? 3 : 0;
		put(k, cpm_hdr(CPM_SVC_LPB, CPM_AP_POWER, 0, 0, CPM_TYPE_ONEWAY), k->end_ss, k->end_event, 1234);
	}
}

static void
make(struct cpm *k, struct cpm_client *c)
{
	memset(k, 0, sizeof(*k));
	memset(c, 0, sizeof(*c));
	the_cpm = k;
	k->req.slots = 8;
	k->resp.slots = 4;
	k->req.next = 5;                        /* whatever ran before left the slots somewhere */
	k->resp.next = 2;
	k->req.msg[5 * CPM_MSG_WORDS] = 0xdeadbeef;
	k->want_seq = 9;
	k->thermal_refuses = -1;
	c->req = (struct mba_q){ blk_rd, blk_wr, &k->req, MBA_MSG_V2, CPM_MSG_WORDS, mba_q_slots(32, CPM_MSG_WORDS), 0 };
	c->resp = (struct mba_q){ blk_rd, blk_wr, &k->resp, MBA_MSG_V2, CPM_MSG_WORDS, mba_q_slots(16, CPM_MSG_WORDS), 0 };
	c->wait_us = wait_us;
	c->ctx = k;
}

#define POLLS 50

static void
msg_tests(void)
{
	uint32_t h = cpm_hdr(7, 5, 13, 9, CPM_TYPE_REQUEST);
	CHECK(h == 0xa09d0705u, "a header's bits, by hand: valid, request, token 9, sequence 13, from 7 to 5");
	CHECK(CPM_HDR_TYPE(h) == 1 && CPM_HDR_TOKEN(h) == 9 && CPM_HDR_SEQ(h) == 13 && CPM_HDR_SRC(h) == 7 && CPM_HDR_DST(h) == 5, "and read back");
	CHECK(cpm_seq_next(1) == 2 && cpm_seq_next(12) == 13 && cpm_seq_next(13) == 1 && cpm_seq_next(0) == 1 && cpm_seq_next(15) == 1,
	    "sequence numbers run 1 to 13");
	CHECK(CPM_LPCM_WORD(CPM_LPCM_SET_RST, 5, 2, 1) == 0x01020504u, "LPCM's word: reset 2 of block 5 released");
	CHECK(mba_q_slots(32, 4) == 8 && mba_q_slots(16, 4) == 4 && mba_q_slots(30, 4) == 0 && mba_q_slots(32, 0) == 0 && mba_q_slots(68, 17) == 0,
	    "slots from the block's size");
	uint32_t req[4], msg[4] = { 0 };
	cpm_request(req, CPM_AP_POWER, CPM_SVC_LPB, 3, 4, 1, 2, 3);
	msg[0] = cpm_hdr(CPM_SVC_LPB, CPM_AP_POWER, 0, 4, CPM_TYPE_RESPONSE);
	CHECK(cpm_reply_error(req, msg) == NULL, "its response is its response");
	msg[0] = cpm_hdr(CPM_SVC_LPB, CPM_AP_POWER, 0, 5, CPM_TYPE_RESPONSE);
	CHECK(IS(cpm_reply_error(req, msg), "a response to another request"), "another token");
	msg[0] = cpm_hdr(CPM_SVC_LPCM, CPM_AP_POWER, 0, 4, CPM_TYPE_RESPONSE);
	CHECK(IS(cpm_reply_error(req, msg), "a response from another service"), "another service");
	msg[0] = cpm_hdr(CPM_SVC_LPB, CPM_AP_POWER, 0, 4, CPM_TYPE_ONEWAY);
	CHECK(IS(cpm_reply_error(req, msg), "not a response"), "a one-way message is no response");
	msg[0] &= ~CPM_HDR_VALID;
	CHECK(IS(cpm_reply_error(req, msg), "not a message"), "no valid bit");
	msg[0] = CPM_INIT_PROTO;
	CHECK(IS(cpm_reply_error(req, msg), "the CPM started the queue protocol over"), "a start-over");
	CHECK(cpm_lpcm_result(-24) && cpm_lpcm_result(0) && !cpm_lpcm_result(-99) && cpm_lpb_result(CPM_LPB_OK) && !cpm_lpb_result(0), "results named");
}

static void
call_tests(void)
{
	struct cpm k;
	struct cpm_client c;
	uint32_t state = 99;

	make(&k, &c);
	CHECK(IS(cpm_power_get(&c, CPM_SS_HSIO_N, &state, POLLS), "the CPM's mailbox has not been started") && k.requests == 0,
	    "nothing is sent before the start");
	CHECK(cpm_start(&c, POLLS) == NULL && k.inits == 1, "the protocol started over");
	CHECK((k.req.config & (MBA_CONFIG_AUTO_ACK | MBA_CONFIG_MSG | MBA_CONFIG_ACK)) == (MBA_CONFIG_AUTO_ACK | MBA_CONFIG_MSG | MBA_CONFIG_ACK) &&
	    (k.resp.config & MBA_CONFIG_AUTO_ACK), "both blocks opened");
	CHECK(!(k.req.status & MBA_STATUS_ACK), "the acknowledge cleared");

	k.lpb_state[CPM_SS_HSIO_N] = 3;
	CHECK(cpm_power_get(&c, CPM_SS_HSIO_N, &state, POLLS) == NULL && state == 3, "a subsystem's state read");
	CHECK(k.last[1] == CPM_LPB_STATE_GET && k.last[2] == 23 && CPM_HDR_DST(k.last[0]) == CPM_SVC_LPB && CPM_HDR_SRC(k.last[0]) == CPM_AP_POWER,
	    "as LPB's get of subsystem 23, from the power controller's service");
	CHECK(cpm_power_get(&c, CPM_SS_GPU, &state, POLLS) == NULL && state == 0, "another, off");
	CHECK(IS(cpm_power_get(&c, CPM_LPB_SUBSYSTEMS, &state, POLLS), "no such subsystem") && k.requests == 2, "a subsystem that is not one: not sent");

	/* more requests than either block has slots, and than there are sequence numbers and tokens */
	for (int i = 0; i < 40; i++) {
		k.lpb_state[CPM_SS_DPU] = 100 + (uint32_t)i;
		CHECK(cpm_power_get(&c, CPM_SS_DPU, &state, POLLS) == NULL && state == 100 + (uint32_t)i, "forty in a row, each its own answer");
	}
	CHECK(k.bad_headers == 0 && k.bad_seq == 0 && k.requests == 42, "every request in the slot and with the number the CPM expected");
	CHECK(c.dropped == 0 && !(k.resp.status & MBA_STATUS_MSG), "nothing dropped, nothing left waiting");

	CHECK(cpm_power_set(&c, CPM_SS_HSIO_N, false, POLLS, POLLS) == NULL && k.lpb_state[CPM_SS_HSIO_N] == 0 && k.last[3] == 0, "a subsystem off at once");
	k.power_lag = 7;
	unsigned waits = k.waits;
	CHECK(cpm_power_set(&c, CPM_SS_HSIO_N, true, POLLS, POLLS) == NULL && k.lpb_state[CPM_SS_HSIO_N] == 3 && k.waits >= waits + 7,
	    "a power-up that ends later: its end waited for");
	k.power_lag = 30;
	CHECK(IS(cpm_power_set(&c, CPM_SS_HSIO_S, true, POLLS, 10), "the CPM started switching the subsystem and never reported the end"),
	    "an end that does not come in time: said");
	k.power_lag = 0;
	for (int i = 0; i < 40; i++) {
		wait_us(&k, 0);
	}
	uint32_t late[CPM_MSG_WORDS];
	CHECK(cpm_event(&c, late, POLLS) && late[1] == CPM_SS_HSIO_S, "the late end is still read as the CPM's own message");
	k.power_lag = -1;
	CHECK(IS(cpm_power_set(&c, CPM_SS_GPU, true, POLLS, POLLS), "the CPM could not switch the subsystem"), "a switch the CPM fails");
	k.power_lag = 0;

	/* a message of the CPM's own before the response: kept, and the response still found */
	k.event_first = true;
	k.lpb_state[CPM_SS_AOC] = 3;
	CHECK(cpm_power_get(&c, CPM_SS_AOC, &state, POLLS) == NULL && state == 3 && c.nkept == 1, "the CPM's own message first: kept, the response found");
	k.event_first = false;
	CHECK(cpm_event(&c, late, POLLS) && late[1] == CPM_SS_GPU && late[2] == CPM_LPB_EVENT_OFF && c.nkept == 0, "and handed out afterwards");
	CHECK(!cpm_event(&c, late, 5), "no event: the polls run out");
	k.event_first = true;                   /* the GPU's power-down ends while HSIO_N's power-up is on its way */
	k.power_lag = 5;
	CHECK(cpm_power_set(&c, CPM_SS_HSIO_N, true, POLLS, POLLS) == NULL, "the end of another subsystem's switch is not this one's");
	k.event_first = false;
	k.power_lag = 0;

	/* resets and clocks */
	CHECK(cpm_reset(&c, 5, 2, true, POLLS) == NULL && k.last[1] == 0x01020504u && CPM_HDR_DST(k.last[0]) == CPM_SVC_LPCM && CPM_HDR_SRC(k.last[0]) == 0,
	    "a reset released: LPCM's word");
	CHECK(cpm_reset(&c, 5, 0, false, POLLS) == NULL && k.last[1] == 0x00000504u, "a reset held");
	CHECK(cpm_clock(&c, 5, 3, true, POLLS) == NULL && k.last[1] == 0x00030502u && k.last[2] == 1, "a clock running: its gate");
	CHECK(cpm_clock(&c, 5, 3, false, POLLS) == NULL && k.last[1] == 0x01030502u && k.last[2] == 1, "a clock stopped");
	CHECK(cpm_clock_auto(&c, 5, 3, true, POLLS) == NULL && k.last[1] == 0x00030502u && k.last[2] == 2, "a clock the CPM may gate by itself");
	CHECK(cpm_clock_auto(&c, 5, 3, false, POLLS) == NULL && k.last[1] == 0x01030502u && k.last[2] == 2, "and may not");
	CHECK(cpm_domain(&c, CPM_PD_HSIO_N, CPM_PD_HSIO_PCIE, true, POLLS) == NULL && k.last[1] == 0x01010201u && k.last[2] == 0, "a power domain inside a subsystem on");
	CHECK(cpm_level(&c, CPM_LPCM_ISPFE, 0, POLLS) == NULL && k.last[1] == 0x00001a00u && k.last[2] == 0, "a block at its fastest");
	CHECK(cpm_level(&c, CPM_LPCM_ISPFE, 5, POLLS) == NULL && k.last[1] == 0x00051a00u, "and at another level");
	CHECK(cpm_domain(&c, CPM_PD_HSIO_S, CPM_PD_HSIO_PCIE, false, POLLS) == NULL && k.last[1] == 0x00010101u, "and one off");
	k.lpcm_result = -8;
	CHECK(IS(cpm_reset(&c, 9, 9, true, POLLS), "invalid arguments"), "LPCM's refusal named");
	k.lpcm_result = -77;
	CHECK(IS(cpm_reset(&c, 9, 9, true, POLLS), "the CPM answered with an error this kernel does not know"), "an unknown error is still an error");
	k.lpcm_result = 0;

	/* an acknowledge that shows late */
	k.req.ack_lag = 4;
	CHECK(cpm_power_get(&c, CPM_SS_DPU, &state, POLLS) == NULL, "an acknowledge on the fifth read");

	/* what goes wrong, and that it stops the client until it is started again */
	k.wrong_token = true;
	CHECK(IS(cpm_power_get(&c, CPM_SS_DPU, &state, POLLS), "no response from the CPM") && c.dropped == 1, "a response with another token: not taken");
	k.wrong_token = false;
	unsigned before = k.requests;
	CHECK(IS(cpm_power_get(&c, CPM_SS_DPU, &state, POLLS), "the CPM's mailbox has not been started") && k.requests == before, "and nothing more is sent");
	CHECK(cpm_start(&c, POLLS) == NULL, "started again");
	k.lpb_state[CPM_SS_DPU] = 3;
	CHECK(cpm_power_get(&c, CPM_SS_DPU, &state, POLLS) == NULL && state == 3 && k.bad_headers == 0 && k.bad_seq == 0, "and it works again, slots and numbers from the start");

	k.wrong_service = true;
	CHECK(IS(cpm_power_get(&c, CPM_SS_DPU, &state, POLLS), "no response from the CPM"), "a response from another service: not taken");
	k.wrong_service = false;
	CHECK(cpm_start(&c, POLLS) == NULL, "started again");
	k.no_response = true;
	CHECK(IS(cpm_reset(&c, 5, 2, true, POLLS), "no response from the CPM"), "no response: said");
	k.no_response = false;
	CHECK(cpm_start(&c, POLLS) == NULL, "started again");
	k.no_response = true;
	CHECK(IS(cpm_power_get(&c, CPM_SS_DPU, &state, POLLS), "no response from the CPM"), "a request the CPM does not answer in time");
	k.no_response = false;
	CHECK(cpm_start(&c, POLLS) == NULL, "started again");
	k.stale_first = true;
	k.lpb_state[CPM_SS_DPU] = 3;
	state = 0;
	CHECK(cpm_power_get(&c, CPM_SS_DPU, &state, POLLS) == NULL && state == 3, "its late answer is not taken for the next request's");
	k.stale_first = false;
	k.start_over_instead = true;
	CHECK(IS(cpm_power_get(&c, CPM_SS_DPU, &state, POLLS), "the CPM started the queue protocol over") && !c.started, "the CPM starting over: said, the client stopped");
	k.start_over_instead = false;
	CHECK(cpm_start(&c, POLLS) == NULL, "started again");
	k.no_ack = true;
	CHECK(IS(cpm_power_get(&c, CPM_SS_DPU, &state, POLLS), "the CPM did not acknowledge the request"), "no acknowledge: said");
	CHECK(IS(cpm_start(&c, POLLS), "the CPM did not acknowledge the start-over message") && !c.started, "nor of a start");
	k.no_ack = false;

	/* mailboxes that are not what this expects */
	make(&k, &c);
	c.req.slots = 0;
	CHECK(IS(cpm_start(&c, POLLS), "the mailboxes are not two queues of four-word messages") && k.inits == 0 && k.req.config == 0, "no slots: nothing written");
	make(&k, &c);
	c.resp.words = 2;
	CHECK(IS(cpm_start(&c, POLLS), "the mailboxes are not two queues of four-word messages"), "two-word messages: refused");
	make(&k, &c);
	c.req.msg_off = 0x40;
	CHECK(IS(cpm_start(&c, POLLS), "the mailboxes are not two queues of four-word messages"), "message registers somewhere unknown: refused");
}

static void
pmic_tests(void)
{
	struct cpm k;
	struct cpm_client c;
	struct cpm_pmic_pad pad = { true, true };
	bool on = true;
	make(&k, &c);
	CHECK(IS(cpm_pmic_rail_is_on(&c, CPM_PMIC_LDO_S(26), &on, POLLS), "the CPM's mailbox has not been started") && on && k.requests == 0,
	    "no supply asked about before the start, the answer left alone");
	CHECK(cpm_start(&c, POLLS) == NULL, "started");
	k.rail_on[80] = 1;
	CHECK(cpm_pmic_rail_is_on(&c, CPM_PMIC_LDO_S(26), &on, POLLS) == NULL && on && k.last[1] == 0x01010050u && k.last[2] == 0 && k.last[3] == 0 &&
	    CPM_HDR_DST(k.last[0]) == 0xa, "LDO26S on: supply 80 asked of service 10, by hand");
	CHECK(cpm_pmic_rail_is_on(&c, CPM_PMIC_LDO_S(27), &on, POLLS) == NULL && !on && k.last[1] == 0x01010051u, "LDO27S off");
	k.rail_on[82] = 1;
	CHECK(cpm_pmic_rail_is_on(&c, CPM_PMIC_LDO_S(28), &on, POLLS) == NULL && on, "the last supply");
	unsigned before = k.requests;
	CHECK(IS(cpm_pmic_rail_is_on(&c, CPM_PMIC_LDO_S(29), &on, POLLS), "no such supply") && k.requests == before, "one past it: not sent");
	k.pad_direction[17] = 1;
	CHECK(cpm_pmic_pad_read(&c, 17, &pad, POLLS) == NULL && pad.output && !pad.high && k.last[1] == 0x03030011u, "pad 17: driven, low");
	k.pad_direction[17] = 0;
	k.pad_value[17] = 1;
	CHECK(cpm_pmic_pad_read(&c, 17, &pad, POLLS) == NULL && !pad.output && pad.high, "pad 17: an input, high");
	k.pmic_status = 5;
	on = true;
	k.rail_on[80] = 0;
	CHECK(IS(cpm_pmic_rail_is_on(&c, 80, &on, POLLS), "the CPM does not allow this kernel that of the PMIC") && on, "not permitted: said, no answer made up");
	k.pmic_status = 6;
	pad = (struct cpm_pmic_pad){ true, false };
	CHECK(IS(cpm_pmic_pad_read(&c, 17, &pad, POLLS), "the PMIC did not answer the CPM") && pad.output && !pad.high, "the PMIC silent: said");
	k.pmic_status = 2;
	CHECK(IS(cpm_pmic_rail_is_on(&c, 80, &on, POLLS), "the CPM did not take the question about the PMIC"), "any other status");
	CHECK(k.pmic_sets == 0, "nothing but the three questions was ever asked");
	CHECK(c.started, "a refusal does not stop the client");
}

/* Bluetooth's two lines, and nothing else, may be set */
static void
bt_pad_tests(void)
{
	struct cpm k;
	struct cpm_client c;
	struct cpm_pmic_pad pad;
	make(&k, &c);
	CHECK(IS(cpm_bt_pad_set(&c, 38, true, POLLS), "the CPM's mailbox has not been started") && k.requests == 0, "nothing set before the start");
	CHECK(cpm_start(&c, POLLS) == NULL, "started");
	k.pad_direction[38] = 1;
	CHECK(cpm_bt_pad_set(&c, CPM_BT_PAD_POWER, true, POLLS) == NULL && k.last[1] == 0x03040026u && k.last[2] == 1 && k.last[3] == 0 &&
	    CPM_HDR_DST(k.last[0]) == 0xa, "the power switch on: pad 38, command 4, value 1, by hand");
	CHECK(cpm_pmic_pad_read(&c, 38, &pad, POLLS) == NULL && pad.output && pad.high, "... and read back");
	CHECK(cpm_bt_pad_set(&c, CPM_BT_PAD_POWER, false, POLLS) == NULL && k.pad_value[38] == 0 && k.last[2] == 0, "off again");
	CHECK(cpm_bt_pad_set(&c, CPM_BT_PAD_LE, true, POLLS) == NULL && k.last[1] == 0x03040027u && k.pad_value[39] == 1, "the other line");
	unsigned before = k.requests;
	for (unsigned nr = 0; nr < 0x10000; nr++) {
		if (nr != 38 && nr != 39 && !IS(cpm_bt_pad_set(&c, (uint16_t)nr, true, POLLS), "not one of Bluetooth's two lines: not sent")) {
			CHECK(false, "another pad");
			break;
		}
	}
	CHECK(k.requests == before && k.pmic_sets == 3 && k.bt_sets == 3, "no other pad is ever asked for");
	k.pmic_status = 5;
	CHECK(IS(cpm_bt_pad_set(&c, 38, true, POLLS), "the CPM does not allow this kernel that of the PMIC") && c.started, "not permitted: said");
	k.pmic_status = 0;
	k.no_response = true;
	CHECK(cpm_bt_pad_set(&c, 38, true, POLLS) != NULL && !c.started, "no answer: said, and the client stops");
}

/* supplies turned on when off and standing at their stock voltage, and nothing else: the USB repeater's two ... */
static void
usb_rail_tests(void)
{
	enum { LDO19M = 31, LDO11M = 23 };              /* by hand: 13 + n - 1 */
	struct cpm k;
	struct cpm_client c;

	make(&k, &c);
	CHECK(IS(cpm_rails_on(&c, cpm_usb_rails, POLLS), "the CPM's mailbox has not been started") && k.requests == 0, "nothing before the start");
	CHECK(cpm_start(&c, POLLS) == NULL, "started");
	k.selector[LDO19M] = 210;                       /* 1.2 V + 210 x 10 mV */
	k.selector[LDO11M] = 160;                       /* 0.4 V + 160 x 5 mV */
	CHECK(cpm_rails_on(&c, cpm_usb_rails, POLLS) == NULL && k.rail_on[LDO19M] == 1 && k.rail_on[LDO11M] == 1, "both on");
	CHECK(k.rail_switches == 2 && k.switched[0] == LDO19M && k.switched[1] == LDO11M, "3.3 V, and the reset's 1.2 V after it");
	k.selector[LDO19M] = 1;
	CHECK(cpm_rails_on(&c, cpm_usb_rails, POLLS) == NULL && k.rail_switches == 2, "on already: left alone, whatever they stand at");
	k.rail_on[LDO19M] = k.rail_on[LDO11M] = 0;
	k.selector[LDO19M] = 211;
	CHECK(IS(cpm_rails_on(&c, cpm_usb_rails, POLLS), "a supply is off and does not stand at its stock voltage: none is turned on"), "3.31 V is not 3.3 V");
	k.selector[LDO19M] = 210;
	k.selector[LDO11M] = 159;
	CHECK(cpm_rails_on(&c, cpm_usb_rails, POLLS) != NULL && k.rail_switches == 2, "nor is 1.195 V 1.2 V, and 3.3 V is not turned on alone");
	k.selector[LDO11M] = 160;
	k.rail_stays_off = true;
	CHECK(IS(cpm_rails_on(&c, cpm_usb_rails, POLLS), "a supply was turned on and still reads off") && k.rail_switches == 3, "read back, and the second left off");
	k.rail_stays_off = false;
	k.rail_refused = true;
	CHECK(IS(cpm_rails_on(&c, cpm_usb_rails, POLLS), "the CPM does not allow this kernel that of the PMIC") && k.rail_switches == 4, "a refusal said");
	CHECK(k.pmic_sets == 0, "never off, never a voltage, never a pad");
	k.no_response = true;
	CHECK(cpm_rails_on(&c, cpm_usb_rails, POLLS) != NULL && !c.started, "no answer: said, and the client stops");
}

/* the voltage of a supply, and what it says about the two counts of the second chip's supplies */
static void
rail_step_tests(void)
{
	struct cpm k;
	struct cpm_client c;
	uint32_t step = 0;

	make(&k, &c);
	CHECK(cpm_start(&c, POLLS) == NULL, "started");
	k.selector[7] = 9;
	CHECK(cpm_pmic_rail_step(&c, 7, &step, POLLS) == NULL && step == 9 && k.rail_switches == 0 && k.pmic_sets == 0, "a voltage read");
	CHECK(IS(cpm_pmic_rail_step(&c, 83, &step, POLLS), "no such supply"), "past the last supply");
	CHECK(strstr(cpm_pmic_count_text(70), "and here") && strstr(cpm_pmic_count_text(105), "wrong") && strstr(cpm_pmic_count_text(0), "neither"), "the two counts");
	CHECK(CPM_PMIC_LDO_S(1) == CPM_PMIC_COUNT_RAIL && CPM_PMIC_BUCK_S(12) + 3 == CPM_PMIC_COUNT_RAIL, "number 55 in one count and the other");
}

/* ... and the sensors' two */
static void
sensor_rail_tests(void)
{
	enum { LDO5S = 0x3b, LDO7S = 0x3d };            /* by hand: 13 + 28 + 13 + 1 + n - 1 */
	struct cpm k;
	struct cpm_client c;
	bool on[CPM_RAILS_A_USER];
	make(&k, &c);
	CHECK(IS(cpm_rails_on(&c, cpm_sensor_rails, POLLS), "the CPM's mailbox has not been started") && k.requests == 0, "nothing before the start");
	CHECK(cpm_start(&c, POLLS) == NULL, "started");
	for (unsigned i = 0; i < CPM_PMIC_RAILS; i++) {
		k.selector[i] = 7;                      /* any other supply's */
	}
	k.selector[LDO7S] = 60;
	k.selector[LDO5S] = 210;
	k.rail_on[LDO5S] = 1;
	CHECK(cpm_rails_read(&c, cpm_sensor_rails, on, POLLS) == NULL && !on[0] && on[1] && k.rail_switches == 0, "read: 1.8 V off, 3.3 V on");
	k.rail_on[LDO5S] = 0;
	CHECK(cpm_rails_on(&c, cpm_sensor_rails, POLLS) == NULL && k.rail_on[LDO7S] == 1 && k.rail_on[LDO5S] == 1, "both on");
	CHECK(k.rail_switches == 2 && k.switched[0] == LDO7S && k.switched[1] == LDO5S && k.pmic_sets == 0, "1.8 V first, nothing else written");
	CHECK(cpm_rails_on(&c, cpm_sensor_rails, POLLS) == NULL && k.rail_switches == 2, "both on already: nothing written");
	k.rail_on[LDO7S] = 0;
	k.selector[LDO5S] = 0;
	CHECK(cpm_rails_on(&c, cpm_sensor_rails, POLLS) == NULL && k.rail_switches == 3 && k.switched[2] == LDO7S, "one on already: left as it is, whatever it is set to");
	k.rail_on[LDO7S] = k.rail_on[LDO5S] = 0;
	CHECK(IS(cpm_rails_on(&c, cpm_sensor_rails, POLLS), "a supply is off and does not stand at its stock voltage: none is turned on") &&
	    k.rail_switches == 3, "3.3 V set to something else: neither turned on");
	k.selector[LDO5S] = 210;
	k.selector[LDO7S] = 61;
	CHECK(cpm_rails_on(&c, cpm_sensor_rails, POLLS) != NULL && k.rail_switches == 3, "1.81 V is not 1.8 V");
	k.selector[LDO7S] = 60;
	k.rail_stays_off = true;
	CHECK(IS(cpm_rails_on(&c, cpm_sensor_rails, POLLS), "a supply was turned on and still reads off") && k.rail_switches == 4, "read back, and 3.3 V left off");
	k.rail_stays_off = false;
	k.rail_refused = true;
	CHECK(IS(cpm_rails_on(&c, cpm_sensor_rails, POLLS), "the CPM does not allow this kernel that of the PMIC") && k.rail_switches == 5, "may read, may not turn on: said");
	k.rail_refused = false;
	k.pmic_status = 5;
	CHECK(IS(cpm_rails_on(&c, cpm_sensor_rails, POLLS), "the CPM does not allow this kernel that of the PMIC") && k.rail_switches == 5, "not permitted: said");
	k.pmic_status = 0;
	for (unsigned i = 0; i < CPM_PMIC_RAILS; i++) {
		CHECK(k.rail_on[i] == 0, "no other supply was ever turned on");
	}
	k.no_response = true;
	CHECK(cpm_rails_on(&c, cpm_sensor_rails, POLLS) != NULL && !c.started, "no answer: said, and the client stops");
}

/* the cameras' five pads, their one supply at its one voltage, and their clocks' one rate */
static void
cam_tests(void)
{
	struct cpm k;
	struct cpm_client c;
	static const uint8_t pads[] = { 2, 5, 8, 9, 15 };
	make(&k, &c);
	CHECK(IS(cpm_cam_pad(&c, 8, true, POLLS), "the CPM's mailbox has not been started") && k.requests == 0, "nothing set before the start");
	CHECK(cpm_start(&c, POLLS) == NULL, "started");
	for (unsigned i = 0; i < sizeof(pads); i++) {
		CHECK(cpm_cam_pad(&c, pads[i], true, POLLS) == NULL && k.pad_direction[pads[i]] == 1 && k.pad_value[pads[i]] == 1, "a pad driven high");
		CHECK(cpm_cam_pad(&c, pads[i], false, POLLS) == NULL && k.pad_value[pads[i]] == 0, "and low");
	}
	unsigned before = k.requests;
	for (unsigned nr = 0; nr < 0x10000; nr++) {
		if (memchr(pads, (int)nr, sizeof(pads)) != NULL && nr < 256) {
			continue;
		}
		if (!IS(cpm_cam_pad(&c, (uint16_t)nr, true, POLLS), "not one of the cameras' pads: not sent")) {
			CHECK(false, "another pad");
			break;
		}
	}
	CHECK(k.requests == before && k.cam_wrong == 0 && k.bt_sets == 0, "no other pad is ever asked for");
	k.stuck = true;
	CHECK(IS(cpm_cam_pad(&c, 9, true, POLLS), "the PMIC's pad did not take the level"), "a pad that does not move: said");
	k.stuck = false;

	unsigned writes = k.cam_sets;
	k.selector[55] = 105;                   /* the boot loader's count: 1.85 V there */
	k.selector[76] = 60;
	CHECK(IS(cpm_cam_io(&c, true, POLLS), "the second power chip's supplies are not numbered as this kernel numbers them: not touched") &&
	    cpm_cam_io(&c, false, POLLS) != NULL && k.cam_sets == writes && k.rail_switches == 0, "another count: nothing written");
	k.selector[55] = 70;                    /* 0.75 V */
	CHECK(cpm_cam_io(&c, true, POLLS) == NULL && k.selector[76] == 65 && k.rail_on[76] == 1, "the interface supply: 1.85 V, then on");
	unsigned sets = k.cam_sets;
	CHECK(cpm_cam_io(&c, true, POLLS) == NULL && k.cam_sets == sets, "on already: nothing set");
	k.selector[76] = 60;
	CHECK(IS(cpm_cam_io(&c, true, POLLS), "the cameras' interface supply is on at another voltage: left alone") && k.cam_sets == sets,
	    "on at another voltage: left");
	k.selector[76] = 65;
	CHECK(cpm_cam_io(&c, false, POLLS) == NULL && k.rail_on[76] == 0 && k.cam_wrong == 0, "off");
	k.stuck = true;
	k.selector[76] = 60;
	CHECK(IS(cpm_cam_io(&c, true, POLLS), "the cameras' interface supply did not take 1.85 V: not switched on") && k.rail_on[76] == 0 && k.cam_wrong == 0,
	    "a voltage not taken: never switched on");
	k.selector[76] = 65;
	CHECK(IS(cpm_cam_io(&c, true, POLLS), "the cameras' interface supply did not switch"), "a supply that does not switch: said");
	k.stuck = false;

	static const struct { unsigned mclk; uint8_t id; } clocks[] = { { 1, 0x27 }, { 2, 0x28 }, { 3, 0x29 }, { 6, 0x2c } };
	for (unsigned i = 0; i < 4; i++) {
		CHECK(cpm_cam_mclk(&c, clocks[i].mclk, true, POLLS) == NULL && k.clock_id == (0x05000402u | (uint32_t)clocks[i].id << 16) &&
		    k.clock_hz == 24576000 && k.clock_on, "a sensor's clock at its rate, then running");
		k.clock_hz = 0;
		CHECK(cpm_cam_mclk(&c, clocks[i].mclk, false, POLLS) == NULL && !k.clock_on && k.clock_hz == 0, "and stopped");
	}
	before = k.requests;
	for (unsigned i = 0; i < 256; i++) {
		if (i != 1 && i != 2 && i != 3 && i != 6) {
			CHECK(IS(cpm_cam_mclk(&c, i, true, POLLS), "not one of the cameras' clocks: not sent"), "another clock");
		}
	}
	CHECK(k.requests == before && k.rail_switches == 0, "no other clock is ever asked for, and no other supply was switched");
	k.pmic_status = 5;
	CHECK(IS(cpm_cam_pad(&c, 8, true, POLLS), "the CPM does not allow this kernel that of the PMIC") && c.started, "not permitted: said");
}

/* the CPM's own notices when it is hot: counted, never in the way of the end of a power-up, however many come */
static void
notice_tests(void)
{
	struct cpm k;
	struct cpm_client c;
	uint32_t state = 0, msg[CPM_MSG_WORDS];
	uint16_t v = 0;
	make(&k, &c);
	CHECK(cpm_start(&c, POLLS) == NULL, "started");
	k.notices = 3;
	k.zone_c[2] = 88;
	for (int i = 0; i < 5; i++) {
		CHECK(cpm_thermal_zone(&c, 2, &v, POLLS) == NULL && v == 88 && c.nkept == 0 && c.dropped == 0, "a response behind three notices");
	}
	CHECK(c.caps == 10, "two of the three are about the CPU's clocks");
	k.notices = 2;
	k.event_first = true;                   /* another subsystem's end, which has to be kept */
	CHECK(cpm_power_get(&c, CPM_SS_AOC, &state, POLLS) == NULL && c.nkept == 1 && cpm_event(&c, msg, POLLS) && msg[1] == CPM_SS_GPU, "the CPM's other messages still are");
	k.event_first = false;
	k.power_lag = 7;
	k.notice_waits = 1;
	CHECK(cpm_power_set(&c, CPM_SS_HSIO_N, true, POLLS, POLLS) == NULL, "a power-up while notices pour in: its end is found");
	k.power_lag = 0;
	unsigned waits = k.waits;
	CHECK(!cpm_event(&c, msg, 50) && k.waits <= waits + 50, "nothing but notices: the polls run out all the same");
}

static void
thermal_read_tests(void)
{
	struct cpm k;
	struct cpm_client c;
	uint16_t v = 7;
	make(&k, &c);
	CHECK(IS(cpm_thermal_zone(&c, 0, &v, POLLS), "the CPM's mailbox has not been started") && v == 7 && k.requests == 0,
	    "no temperature asked before the start, the answer left alone");
	CHECK(cpm_start(&c, POLLS) == NULL, "started");
	k.zone_c[0] = 41;
	k.zone_c[9] = 38;
	CHECK(cpm_thermal_zone(&c, 0, &v, POLLS) == NULL && v == 41 && k.last[1] == 0x00000001u && k.last[2] == 0 && k.last[3] == 0 &&
	    CPM_HDR_DST(k.last[0]) == 0x15 && CPM_HDR_SRC(k.last[0]) == 0x6f, "the big core's zone: command 1 to service 0x15, by hand");
	CHECK(cpm_thermal_zone(&c, 9, &v, POLLS) == NULL && v == 38 && k.last[1] == 0x00090001u, "the last zone");
	k.ntc_share[7] = 33000;
	CHECK(cpm_thermal_ntc(&c, 7, &v, POLLS) == NULL && v == 33000 && k.last[1] == 0x00070009u, "the thermistor by the chip: command 9");
	unsigned before = k.requests;
	CHECK(IS(cpm_thermal_zone(&c, 10, &v, POLLS), "no such zone") && IS(cpm_thermal_ntc(&c, 8, &v, POLLS), "no such thermistor") &&
	    k.requests == before && v == 33000, "one past each: not sent");
	static const struct { int8_t status; const char *why; } refusals[] = {
		{ -3, "the sensor is not ready" }, { -16, cpm_thermal_is_off }, { -17, "the CPM wants something else done first" },
		{ -31, "the sensor is in no state to be read" }, { 1, "the CPM refused the request about a temperature" },
		{ -128, "the CPM refused the request about a temperature" },
	};
	for (unsigned i = 0; i < sizeof(refusals) / sizeof(refusals[0]); i++) {
		k.thermal_status = refusals[i].status;
		v = 99;
		const char *why = cpm_thermal_zone(&c, 3, &v, POLLS);
		CHECK(IS(why, refusals[i].why) && v == 99 && c.started, "a refusal named, no temperature made up");
		CHECK(cpm_thermal_nothing_now(why) == (refusals[i].status == -3 || refusals[i].status == -16 || refusals[i].status == -31),
		    "off, not ready and asleep are no failure, the others are");
	}
	k.thermal_status = 0;
	CHECK(k.ntold == 0, "reading tells the CPM nothing");
	k.no_response = true;
	CHECK(IS(cpm_thermal_zone(&c, 0, &v, POLLS), "no response from the CPM") && !c.started && v == 99, "no answer: said, and the client stops");
}

/* every message of a zone's settings, as Android's module sends them, worked out by hand from the stock device tree */
static void
thermal_set_tests(void)
{
	struct cpm k;
	struct cpm_client c;
	static const uint32_t big[][3] = {
		{ 0x0000000f, 5, 0 }, { 0x0000050a, 2, 0 }, { 0x0000060a, 1, 0 }, { 0x0000000a, 68, 0 }, { 0x0000010a, 68, 0 },
		{ 0x0000020a, 50, 0 }, { 0x0000040a, 50, 0 }, { 0x00001a0b, 0, 0 },
		{ 0x00000003, 0x5f555014, 0x73666b61 }, { 0x00000004, 0x05050505, 0x03050205 }, { 0x00000005, 0x00010101, 0x02010101 },
	};
	static const uint32_t mem_trips[][3] = {
		{ 0x0008010b, 0, 0 }, { 0x00080003, 0x5f5a4614, 0x73696662 }, { 0x00080004, 0x04050505, 0x03696662 }, { 0x00080005, 0, 0x02000000 },
	};
	make(&k, &c);
	CHECK(cpm_start(&c, POLLS) == NULL, "started");
	CHECK(cpm_thermal_ntc_enable(&c, POLLS) == NULL && k.ntold == 1 && k.told[0][0] == 8 && k.told[0][1] == 0 && k.told[0][2] == 0,
	    "the thermistors measured: command 8 and nothing with it");
	k.ntold = 0;
	CHECK(cpm_thermal_set_stock(&c, 0, POLLS) == NULL && k.ntold == 11 && memcmp(k.told, big, sizeof(big)) == 0, "the big core's zone, word for word");
	k.ntold = 0;
	CHECK(cpm_thermal_set_stock(&c, 8, POLLS) == NULL && k.ntold == 11 && memcmp(k.told[7], mem_trips, sizeof(mem_trips)) == 0, "the memory's: no PI, its trips");
	unsigned before = k.requests;
	CHECK(IS(cpm_thermal_set_stock(&c, 10, POLLS), "no such zone") && k.requests == before, "a zone that is none: not sent");

	/* whatever zone: only the five commands that set a zone, no trip over 115, one of them "hot" */
	for (uint8_t z = 0; z < CPM_THERMAL_ZONES; z++) {
		k.ntold = 0;
		CHECK(cpm_thermal_set_stock(&c, z, POLLS) == NULL && k.ntold == 11, "every zone taken");
		for (unsigned i = 0; i < 11; i++) {
			uint32_t cmd = k.told[i][0] & 0xff;
			CHECK((cmd == 15 || cmd == 10 || cmd == 11 || (cmd >= 3 && cmd <= 5)) && k.told[i][0] >> 16 == z, "a command that sets this zone");
			for (unsigned b = 0; cmd == 3 && b < 8; b++) {
				uint32_t trip = k.told[i][1 + b / 4] >> (8 * (b % 4)) & 0xff;
				CHECK(trip >= 12 && trip <= 115 && (b == 7) == (trip == 115), "its trips: the last one 115, the others under it");
			}
			CHECK(cmd != 5 || k.told[i][2] >> 24 == 2, "the last trip is hot");
			CHECK(cmd != 11 || (k.told[i][0] >> 8 & 0xe4) == 0, "no table asked for that was not given");
		}
	}
	/* a refusal ends it there */
	for (int at = 0; at < 11; at++) {
		k.ntold = 0;
		k.thermal_refuses = at;
		CHECK(IS(cpm_thermal_set_stock(&c, 4, POLLS), "the CPM wants something else done first") && (int)k.ntold == at + 1 && c.started,
		    "refused: said, and nothing more sent for the zone");
	}
	k.thermal_refuses = -1;
	k.no_response = true;
	k.ntold = 0;
	CHECK(IS(cpm_thermal_set_stock(&c, 4, POLLS), "no response from the CPM") && !c.started && k.ntold == 0, "no answer: the client stops");
}

int
main(void)
{
	msg_tests();
	call_tests();
	pmic_tests();
	bt_pad_tests();
	usb_rail_tests();
	rail_step_tests();
	sensor_rail_tests();
	cam_tests();
	notice_tests();
	thermal_read_tests();
	thermal_set_tests();
	printf("lga_cpm_test: %d checks, %d failed\n", checks, failed);
	return failed ? 1 : 0;
}
