/* SPDX-License-Identifier: MIT-0 */
/* sit_start.c: the SIT client's start and its data contexts. See sit_client.h */
#include "sit_internal.h"

static uint32_t
wait_after(uint8_t tries)
{
	return AGAIN_MS << (tries < 5 ? tries : 5);
}

bool
sitc_registered(const struct sit_client *c)
{
	return c->s.reg == PHONE_REG_HOME || c->s.reg == PHONE_REG_ROAMING;
}

static bool
wants_data(const struct sit_client *c)
{
	return c->cfg.apn[0] != 0 && !c->s.data.up && c->data_tries < TRIES && c->now >= c->data_again &&
	       (c->s.reg == PHONE_REG_HOME || (c->s.reg == PHONE_REG_ROAMING && c->cfg.abroad));
}

static bool
wants_ims(const struct sit_client *c)
{
	return c->cfg.ims && !c->ims_told && c->ims_tries < TRIES && c->now >= c->ims_again && sitc_registered(c);
}

void
sitc_restart_steps(struct sit_client *c, uint8_t step)
{
	c->step = step;
	c->tries = 0;
	c->not_before = c->now;
}

static bool
ask_context(struct sit_client *c, bool ims)
{
	struct sit_context x = { .cid = ims ? 2 : 1, .tech = c->raw_tech, .ip = ims ? c->cfg.ims_ip : c->cfg.ip, .ims = ims,
		.apn = ims ? c->cfg.ims_apn : c->cfg.apn };

	return sitc_ask(c, SIT_DATA, sit_put_data(c->question, &x), SIT_FOR_STEP, 0, DATA_MS);
}

/* the next question of the start, if it is time for one */
void
sitc_advance(struct sit_client *c)
{
	uint8_t *q = c->question;
	bool sent = true;

	for (uint32_t i = 0; i < SIT_ASKS; i++) {
		if (c->asks[i].until != 0 && c->asks[i].why == SIT_FOR_STEP) {
			return;
		}
	}
	if (c->now < c->not_before) {
		return;
	}
	switch (c->step) {
	case STEP_CARD:
		if (c->s.sim != PHONE_SIM_READY || !c->want_radio || !c->cfg.radio) {
			return;
		}
		sitc_restart_steps(c, c->cfg.apn[0] != 0 || c->cfg.ims ? STEP_ATTACH : STEP_5G);
		return;
	case STEP_ATTACH:
		sent = sitc_ask(c, SIT_ATTACH, c->cfg.apn[0] != 0 ? sit_put_attach(q, c->cfg.apn, c->cfg.ip) :
		    sit_put_attach(q, c->cfg.ims_apn, c->cfg.ims_ip), SIT_FOR_STEP, 0, ANSWER_MS);
		break;
	case STEP_PROFILE:
		if (c->cfg.apn[0] == 0) {
			c->step = STEP_5G;
			return;
		}
		sent = sitc_ask(c, SIT_PROFILE, sit_put_profile(q, c->cfg.apn, c->cfg.ip), SIT_FOR_STEP, 0, ANSWER_MS);
		break;
	case STEP_5G:
		if (c->cfg.nr) {
			c->step = STEP_RADIO;           /* (left as the modem has it) */
			return;
		}
		sent = sitc_ask_byte(c, SIT_5G_MODE, 0, 1, SIT_FOR_STEP);
		break;
	case STEP_RADIO:
		if (c->s.power == PHONE_RADIO_ON) {
			c->look |= LOOK_NETWORK;        /* (from before this program began) */
			c->step = STEP_REGISTER;
			return;
		}
		sitc_say(c, "the radio is switched ON");
		sent = sitc_ask_byte(c, SIT_RADIO, 2, 6, SIT_FOR_STEP);
		break;
	case STEP_REGISTER:
		if (sitc_registered(c) && c->s.power == PHONE_RADIO_ON) {
			sitc_restart_steps(c, c->cfg.apn[0] != 0 || c->cfg.ims ? STEP_ALLOW : STEP_DONE);
		}
		return;
	case STEP_ALLOW:
		sent = sitc_ask_byte(c, SIT_ALLOW_DATA, 1, 2, SIT_FOR_STEP);
		break;
	case STEP_ALLOW2:
		sent = sitc_ask_byte(c, SIT_ALLOW_PACKET, 1, 1, SIT_FOR_STEP);
		break;
	case STEP_QUIET:
		/* The network is left first and found again: a context asked for before that is over was refused (36) */
		if ((c->now - c->last_said >= QUIET_MS && c->now - c->settle_from >= QUIET_MS) || c->now - c->settle_from >= QUIET_MOST_MS) {
			if (sitc_registered(c)) {
				sitc_restart_steps(c, STEP_DATA);
			}
		}
		return;
	case STEP_DATA:
		if (!wants_data(c)) {
			sitc_restart_steps(c, STEP_IMS_START);
			return;
		}
		sent = ask_context(c, false);
		break;
	case STEP_IMS_START:
		if (!wants_ims(c)) {
			sitc_restart_steps(c, STEP_DONE);
			return;
		}
		sent = sitc_ask_byte(c, SIT_IMS_START, 0x0101, 2, SIT_FOR_STEP);
		break;
	case STEP_IMS_DATA:
		if (c->ims_up) {
			sitc_restart_steps(c, STEP_IMS_MENU);
			return;
		}
		sent = ask_context(c, true);
		break;
	case STEP_IMS_MENU:
		sent = sitc_ask(c, SIT_IMS_MENU, sit_put_ims_menu(q), SIT_FOR_STEP, 0, ANSWER_MS);
		break;
	case STEP_IMS_MENU2:
		sent = sitc_ask(c, SIT_IMS_MENU, sit_put_ims_menu2(q), SIT_FOR_STEP, 0, ANSWER_MS);
		break;
	case STEP_IMS_TELL: {
		uint32_t n = sit_put_ims_bearer(q, c->ims_item, c->ims_item_n);

		if (n == 0) {
			sitc_say(c, "IMS: its context has no server's address: no calls and texts over LTE");
			c->ims_tries = TRIES;
			sitc_restart_steps(c, STEP_DONE);
			sitc_changed(c);
			return;
		}
		sent = sitc_ask(c, SIT_IMS_BEARER, n, SIT_FOR_STEP, 0, ANSWER_MS);
		break;
	}
	default:
		if (wants_data(c)) {
			sitc_restart_steps(c, STEP_DATA);
		} else if (wants_ims(c)) {
			sitc_restart_steps(c, STEP_IMS_START);
		}
		return;
	}
	if (!sent) {
		c->not_before = c->now + SEC;
	}
}

static void
data_refused(struct sit_client *c, uint32_t why)
{
	c->s.data_error = (uint16_t)why;
	c->data_again = c->now + wait_after(c->data_tries++);
	sitc_say(c, "data: refused (%u), %s", why, c->data_tries < TRIES ? "asked for again later" : "given up until the network changes");
	sitc_changed(c);
}

static void
ims_refused(struct sit_client *c, uint32_t why)
{
	c->s.ims_error = (uint16_t)why;
	c->ims_again = c->now + wait_after(c->ims_tries++);
	c->ims_told = false;
	sitc_say(c, "IMS: refused (%u), %s", why, c->ims_tries < TRIES ? "asked for again later" : "given up until the network changes");
	sitc_changed(c);
}

static void
take_data(struct sit_client *c, const uint8_t *item, uint32_t n)
{
	struct phone_data d = { .up = sit_item_up(item) };
	static const uint8_t none[16];

	if (d.up) {
		d.has4 = (item[4] & SIT_IP4) != 0 && memcmp(item + 5, none, 4) != 0;
		d.has6 = (item[4] & SIT_IP6) != 0 && memcmp(item + 9, none, 16) != 0;
		memcpy(d.ip4, item + 5, 4);
		memcpy(d.ip6, item + 9, 16);
		for (uint32_t i = 0; i < 2; i++) {
			memcpy(d.dns4[i], item + 26 + 20 * i, 4);
			memcpy(d.dns6[i], item + 30 + 20 * i, 16);
		}
		d.mtu = n >= 131 ? sit_get32(item + 127) : 0;
		if (d.mtu < 1280 || d.mtu > 9000) {
			d.mtu = 0;
		}
	}
	if (memcmp(&d, &c->s.data, sizeof(d)) != 0) {
		bool was = c->s.data.up;

		c->s.data = d;
		if (d.up) {
			c->s.data_error = 0;
			c->data_tries = 0;
		} else if (was) {
			c->data_again = c->now + 3 * SEC;
		}
		if (d.up != was) {
			sitc_say(c, "data: %s", d.up ? "UP" : "down");
		}
		sitc_changed(c);
	}
}

static void
ims_context_gone(struct sit_client *c)
{
	c->ims_up = c->ims_told = false;
	c->ims_item_n = 0;
	c->ims = (struct sit_ims_reg){ .registered = false };
	c->ims_again = c->now + 3 * SEC;
	sitc_say(c, "IMS: its context is gone");
	sitc_changed(c);
}

/* every context there is: one that is not in the list any more has ended */
void
sitc_heard_contexts(struct sit_client *c, const uint8_t *p, uint32_t n)
{
	uint32_t count = n > 0 ? p[0] : 0, size = n > 1 ? sit_item_size(n - 1, count) : 0;
	bool one = false, two = false;

	if (n == 0 || (count != 0 && size == 0)) {
		c->broken++;
		return;
	}
	for (uint32_t i = 0; i < count; i++) {
		const uint8_t *item = p + 1 + i * size;

		if (item[2] == 1 && c->cfg.apn[0] != 0) {
			one = true;
			take_data(c, item, size);
		} else if (item[2] == 2 && sit_item_up(item)) {
			two = true;
			if (!c->ims_up && c->cfg.ims && size <= sizeof(c->ims_item)) {
				memcpy(c->ims_item, item, size);
				c->ims_item_n = size;
				c->ims_up = true;
			}
		}
	}
	if (!one && c->s.data.up) {
		static const uint8_t nothing[SIT_ITEM];

		take_data(c, nothing, sizeof(nothing));
	}
	if (!two && c->ims_up) {
		ims_context_gone(c);
	}
}

/* the answer to the question of this step. error: the modem's, or -1 for none that came */
void
sitc_step_answered(struct sit_client *c, const struct sit_ask *a, int error, const struct sit_message *m)
{
	uint8_t was = c->step;
	bool item = m != NULL && m->n >= SIT_HEAD + SIT_ITEM;
	uint32_t why = error != 0 ? (uint32_t)(error < 0 ? 0xffff : error) : item ? sit_get16(m->m + 12) : 0xfffe;

	c->not_before = c->now;
	switch (was) {
	case STEP_RADIO:
		if (error != 0) {
			c->not_before = c->now + wait_after(c->tries++);
			sitc_say(c, "the radio did not go on (%d): again later", error);
			return;
		}
		c->look |= LOOK_NETWORK;
		break;
	case STEP_DATA:
		if (error == 0 && item && m->m[14] == 1 && sit_item_up(m->m + 12)) {
			take_data(c, m->m + 12, m->n - 12);
		} else {
			data_refused(c, why);
			if (error < 0) {
				c->look |= LOOK_DATA;   /* (it may be up all the same: seen in the list, not asked for twice) */
			}
		}
		break;
	case STEP_IMS_DATA:
		if (error == 0 && item && m->m[14] == 2 && sit_item_up(m->m + 12) && m->n - 12 <= sizeof(c->ims_item)) {
			c->ims_item_n = m->n - 12;
			memcpy(c->ims_item, m->m + 12, c->ims_item_n);
			c->ims_up = true;
		} else {
			ims_refused(c, why);
			sitc_restart_steps(c, STEP_DONE);
			return;
		}
		break;
	case STEP_IMS_TELL:
		if (error != 0) {
			ims_refused(c, why);
		} else {
			c->ims_told = true;
			sitc_say(c, "IMS: its context is told to it: it registers");
		}
		break;
	default:
		if (error != 0) {                       /* (settings: to ask twice does no harm, and without the attach's there is no data) */
			bool again = ++c->tries < 3;

			sitc_say(c, "question %04x of the start: error %d, %s", a->what, error, again ? "asked again" : "on without it");
			if (again) {
				c->not_before = c->now + SEC;
				return;
			}
		}
		c->settle_from = c->now;
		break;
	}
	sitc_restart_steps(c, was + 1);
}
