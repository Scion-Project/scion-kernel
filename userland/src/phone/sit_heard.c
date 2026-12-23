/* SPDX-License-Identifier: MIT-0 */
/* sit_heard.c: what the modem says to the SIT client. See sit_client.h */
#include "sit_internal.h"

/* everything known is void. */
void
sitc_forget(struct sit_client *c)
{
	for (uint32_t i = 0; i < PHONE_CALLS; i++) {
		if (c->lines[i].c.id != 0) {
			sitc_line_ended(c, &c->lines[i], PHONE_END_LOST);
		}
	}
	for (uint32_t i = 0; i < SIT_ASKS; i++) {
		if (c->asks[i].until != 0 && c->asks[i].why == SIT_FOR_PIN) {
			c->host.pin(c->host.arg, PHONE_UNCERTAIN);
		}
	}
	memset(c->asks, 0, sizeof(c->asks));
	if (c->text_busy) {
		c->text_busy = false;
		memset(c->text, 0, sizeof(c->text));
		c->host.text_sent(c->host.arg, c->text_tag, PHONE_UNCERTAIN, 0, 0);
	}
	memset(&c->card, 0, sizeof(c->card));
	memset(c->ims_item, 0, sizeof(c->ims_item));
	memset(c->centre, 0, sizeof(c->centre));
	c->has_centre = c->ims_up = c->ims_told = false;
	c->ims = (struct sit_ims_reg){ .registered = false };
	c->reg_voice = PHONE_REG_NONE;
	c->raw_tech = 14;
	c->data_tries = c->ims_tries = 0;
	c->data_again = c->ims_again = 0;
	c->look = 0;
	c->next_look = 0;
	sitc_restart_steps(c, STEP_CARD);
	c->s = (struct phone_state){ .gen = c->s.gen, .power = c->here ? PHONE_STARTING : PHONE_NO_MODEM, .pin_tries = -1, .puk_tries = -1,
		.bars = -1 };
}

static void
modem_talks(struct sit_client *c)
{
	if (c->s.power == PHONE_STARTING) {
		sitc_say(c, "the modem is ready");
		c->s.power = PHONE_RADIO_OFF;
		c->look |= LOOK_CARD | LOOK_CALLS | LOOK_DATA;
		sitc_changed(c);
	}
}

static void
heard_radio(struct sit_client *c, uint32_t state, bool answer)
{
	/* The answer and the word said by itself count differently: "on" is 2 to 10, and 2 */
	bool on = answer ? state >= 2 && state <= 10 : state == 2;
	uint8_t power = on ? PHONE_RADIO_ON : PHONE_RADIO_OFF;

	modem_talks(c);
	if (c->s.power == power) {
		return;
	}
	c->s.power = power;
	if (on) {
		c->look |= LOOK_CARD | LOOK_NETWORK;
	} else {
		c->s.reg = PHONE_REG_NONE;
		c->reg_voice = PHONE_REG_NONE;
		c->s.tech = PHONE_TECH_NONE;
		c->s.bars = -1;
		c->s.dbm = 0;
		c->s.data = (struct phone_data){ .up = false };
		c->ims_up = c->ims_told = false;
		c->ims = (struct sit_ims_reg){ .registered = false };
		c->data_tries = c->ims_tries = 0;
		if (c->step > STEP_RADIO) {
			sitc_restart_steps(c, STEP_CARD);
			c->not_before = c->now + AGAIN_MS;
		}
	}
	sitc_say(c, "the radio is %s", on ? "ON" : "off");
	sitc_changed(c);
}

static void
heard_card(struct sit_client *c, int error, const struct sit_message *m)
{
	uint8_t was = c->s.sim, sim = PHONE_SIM_UNKNOWN;       /* (an answer that says nothing: asked again) */

	if (error == SIT_E_NO_SIM) {
		sim = PHONE_SIM_NONE;
	} else if (error == 0 && sit_read_card(m, &c->card)) {
		static const uint8_t by_app[] = { PHONE_SIM_UNKNOWN, PHONE_SIM_UNKNOWN, PHONE_SIM_PIN, PHONE_SIM_PUK, PHONE_SIM_REFUSED,
			PHONE_SIM_READY };

		sim = c->card.card == 0 ? PHONE_SIM_NONE : c->card.card == 2 || c->card.card == 4 ? PHONE_SIM_BROKEN :
		    c->card.app < sizeof(by_app) ? by_app[c->card.app] : PHONE_SIM_UNKNOWN;
	} else {
		c->broken += error == 0;
	}
	c->s.sim = sim;
	c->s.pin_tries = c->card.pin_tries;
	c->s.puk_tries = c->card.puk_tries;
	if (was == PHONE_SIM_READY && sim != PHONE_SIM_READY && sim != PHONE_SIM_UNKNOWN) {
		sitc_restart_steps(c, STEP_CARD);            /* (another card may come: its start is made anew) */
		c->has_centre = false;
	}
	if (was != sim) {
		static const char *const name[] = { "not known yet", "none", "not usable", "wants its PIN", "wants its PUK",
			"refused by an operator's lock", "ready" };

		sitc_say(c, "the SIM: %s", name[sim]);
	}
	sitc_changed(c);
}

static uint8_t
reg_of(uint8_t state)
{
	switch (state >= 10 ? state - 10 : state) {     /* (10 more: only emergency calls. Here that is the same as no service) */
	case 1: return state == 1 ? PHONE_REG_HOME : PHONE_REG_NONE;
	case 2: return PHONE_REG_SEARCHING;
	case 3: return PHONE_REG_DENIED;
	case 5: return state == 5 ? PHONE_REG_ROAMING : PHONE_REG_NONE;
	default: return PHONE_REG_NONE;
	}
}

static uint8_t
tech_of(uint8_t raw)
{
	switch (raw) {
	case 1: case 2: case 16: return PHONE_TECH_2G;
	case 3: case 9: case 10: case 11: case 15: case 18: case 19: return PHONE_TECH_3G;
	case 14: case 20: return PHONE_TECH_LTE;
	case 21: case 22: return PHONE_TECH_5G;
	default: return PHONE_TECH_NONE;
	}
}

static void
heard_packet(struct sit_client *c, const struct sit_message *m)
{
	uint8_t reg = reg_of(m->m[12]), was = c->s.reg;

	c->s.reg = reg;
	c->s.tech = sitc_registered(c) ? tech_of(m->m[15]) : PHONE_TECH_NONE;
	if (sitc_registered(c)) {
		c->raw_tech = m->m[15] != 0 ? m->m[15] : 14;
	} else {
		c->s.bars = -1;
		c->s.dbm = 0;
	}
	if (reg != was) {
		static const char *const name[] = { "none", "searching", "refused", "at home", "roaming" };

		sitc_say(c, "network: %s, technology %u", name[reg], c->s.tech);
		c->data_tries = c->ims_tries = 0;       /* (another network, another answer) */
		c->data_again = c->ims_again = 0;
		c->look |= LOOK_OPERATOR | LOOK_SIGNAL;
	}
	sitc_changed(c);
}

static void
heard_operator(struct sit_client *c, const struct sit_message *m)
{
	memset(c->s.oper, 0, sizeof(c->s.oper));
	for (uint32_t i = 0; i < 6 && m->m[12 + i] >= '0' && m->m[12 + i] <= '9'; i++) {
		c->s.oper[i] = (char)m->m[12 + i];
	}
	memset(c->s.network, 0, sizeof(c->s.network));
	for (uint32_t i = 0; m->n >= 114 && i < 64 && m->m[50 + i] >= 0x20 && m->m[50 + i] != 0x7f; i++) {
		c->s.network[i] = (char)m->m[50 + i];
	}
	sitc_changed(c);
}

static void
heard_signal(struct sit_client *c, const uint8_t *p, uint32_t n)
{
	struct sit_levels l;
	int dbm;
	int8_t bars;

	sit_read_levels(p, n, &l);
	dbm = c->s.tech == PHONE_TECH_5G ? (l.nr != 0 ? l.nr : l.lte) : c->s.tech == PHONE_TECH_LTE ? l.lte :
	    c->s.tech == PHONE_TECH_3G ? l.umts : c->s.tech == PHONE_TECH_2G ? l.gsm : 0;
	bars = phone_bars(c->s.tech == PHONE_TECH_5G && l.nr == 0 ? PHONE_TECH_LTE : c->s.tech, dbm);
	c->s.dbm = (int16_t)dbm;
	if (bars != c->s.bars) {                        /* (it is said every second or two: passed on when it shows) */
		c->s.bars = bars;
		sitc_changed(c);
	}
}

static void
heard_text(struct sit_client *c, const struct sit_message *m, bool ims)
{
	bool whole = m->n >= 10 && m->n >= 10u + m->m[9] && m->m[9] != 0, kept;

	if (m->n < 10) {
		c->broken++;
		return;
	}
	/* one that is cut short is not taken: said so, the network sends it again */
	kept = whole && c->host.text(c->host.arg, m->m + 10, m->m[9]);
	c->broken += !whole;
	sitc_say(c, "a text or a report came: %s", kept ? "kept" : "NOT KEPT: left with the network");
	(void)sitc_ask(c, ims ? SIT_IMS_TEXT_ACK : SIT_TEXT_ACK, sit_put_text_ack(c->question, kept, m->m[8]), SIT_FOR_NOTHING, 0, ANSWER_MS);
}

static void
heard_said(struct sit_client *c, const struct sit_message *m)
{
	struct sit_call k;

	switch (m->what) {
	case SIT_READY:
		modem_talks(c);
		break;
	case SIT_RESET:
	case SIT_RESTARTED:
		sitc_say(c, "the modem starts over (%04x)", m->what);
		sitc_forget(c);
		sitc_changed(c);
		break;
	case SIT_RADIO_CHANGED:
		if (m->n >= 12) {
			heard_radio(c, sit_get32(m->m + 8), false);
		}
		break;
	case SIT_SIM_CHANGED:
		c->look |= LOOK_CARD;
		break;
	case SIT_NETWORK_CHANGED:
		c->look |= LOOK_VOICE | LOOK_PACKET;
		break;
	case SIT_SIGNAL_CHANGED:
		heard_signal(c, m->m + 8, m->n - 8);
		break;
	case SIT_DATA_CHANGED:
		sitc_heard_contexts(c, m->m + 8, m->n - 8);
		break;
	case SIT_CALLS_CHANGED:
	case SIT_RING:
		c->look |= LOOK_CALLS;
		break;
	case SIT_IMS_RING:
		if (sit_read_ims_ring(m, &k)) {
			sitc_line_rings(c, &k, true);
		} else {
			c->broken++;
		}
		break;
	case SIT_IMS_CALL:
		sitc_heard_ims_call(c, m);
		break;
	case SIT_IMS_REG: {
		struct sit_ims_reg r;

		if (!sit_read_ims_reg(m, &r)) {
			break;
		}
		if (r.registered != c->ims.registered || r.voice != c->ims.voice || r.texts != c->ims.texts || r.status != c->ims.status) {
			sitc_say(c, "IMS: %s, calls %s, texts %s (status %u)", r.registered ? "REGISTERED" : "not registered", r.voice ? "yes" : "no",
			    r.texts ? "yes" : "no", r.status);
		}
		c->ims = r;
		c->s.ims_error = r.registered ? 0 : r.status;
		c->ims_tries = r.registered ? 0 : c->ims_tries;
		sitc_changed(c);
		break;
	}
	case SIT_TEXT_CAME:
	case SIT_REPORT_CAME:
		heard_text(c, m, false);
		break;
	case SIT_IMS_TEXT_CAME:
	case SIT_IMS_REPORT_CAME:
		heard_text(c, m, true);
		break;
	default:
		c->unknown++;
		break;
	}
}

static void
text_done(struct sit_client *c, enum phone_result r, uint32_t cause, uint8_t reference)
{
	c->text_busy = false;
	memset(c->text, 0, sizeof(c->text));
	sitc_say(c, "a text: %s (%u)", r == PHONE_OK ? "the network has it" : r == PHONE_UNCERTAIN ? "NO ANSWER: it may have gone" : "refused", cause);
	c->host.text_sent(c->host.arg, c->text_tag, r, cause, reference);
}

void
sitc_text_out(struct sit_client *c)
{
	uint32_t n = sit_put_text(c->question, c->text_ims, c->has_centre ? c->centre : NULL, c->text, c->text_n);

	if (!sitc_ask(c, c->text_ims ? SIT_IMS_TEXT : SIT_TEXT, n, SIT_FOR_TEXT, 0, TEXT_MS)) {
		text_done(c, PHONE_NOT_NOW, 0, 0);
	}
}

/* an answer (m), or none that came in time (m is NULL, error -1) */
static void
answered(struct sit_client *c, const struct sit_ask *a, int error, const struct sit_message *m)
{
	struct sit_line *l = sitc_line_of(c, a->about);

	switch (a->why) {
	case SIT_FOR_STEP:
		sitc_step_answered(c, a, error, m);
		break;
	case SIT_FOR_LOOK:
		if (error < 0) {
			break;                          /* (looked at again with the next round) */
		}
		if (a->what == SIT_SIM) {
			heard_card(c, error, m);
		} else if (error != 0) {
			break;
		} else if (a->what == SIT_RADIO_STATE && m->n >= 16) {
			heard_radio(c, sit_get32(m->m + 12), true);
		} else if (a->what == SIT_REG_VOICE && m->n >= 15) {
			c->reg_voice = reg_of(m->m[12]);
			sitc_changed(c);
		} else if (a->what == SIT_REG_PACKET && m->n >= 16) {
			heard_packet(c, m);
		} else if (a->what == SIT_OPERATOR && m->n >= 18) {
			heard_operator(c, m);
		} else if (a->what == SIT_SIGNAL && m->n > 14) {
			heard_signal(c, m->m + 12, m->n - 12);
		} else if (a->what == SIT_CALLS) {
			sitc_heard_calls(c, m, false);
		} else if (a->what == SIT_DATA_LIST) {
			sitc_heard_contexts(c, m->m + 12, m->n - 12);
		} else {
			c->broken++;
		}
		break;
	case SIT_FOR_PIN:
		c->look |= LOOK_CARD;                   /* (how many tries are left is on the card) */
		sitc_say(c, "the PIN: %s", error == 0 ? "right" : error == SIT_E_WRONG_PIN ? "WRONG" : error < 0 ? "no answer" : "refused");
		c->host.pin(c->host.arg, error == 0 ? PHONE_OK : error == SIT_E_WRONG_PIN ? PHONE_WRONG_PIN : error < 0 ? PHONE_UNCERTAIN :
		    PHONE_REFUSED);
		break;
	case SIT_FOR_DIAL:
		if (l != NULL && error > 0) {
			sitc_say(c, "call %u: refused (error %d)", l->c.id, error);
			sitc_line_ended(c, l, PHONE_END_FAILED);
		} else if (l != NULL && error < 0) {
			sitc_say(c, "call %u: no answer to the dialling", l->c.id);
		}
		break;                                  /* (accepted: how it goes on is said by itself, and doubted after DOUBT_MS) */
	case SIT_FOR_ANSWER:
		if (l != NULL && error != 0) {
			l->answering = false;           /* (it still rings, or is active: the modem says which) */
			sitc_say(c, "call %u: not answered (error %d)", l->c.id, error);
			c->look |= LOOK_CALLS;
		}
		break;
	case SIT_FOR_HANG_UP:
		if (l != NULL && error > 0) {
			/* "no such call", if it ended just before: the list says whether it is still there */
			(void)sitc_ask(c, SIT_CALLS, SIT_HEAD, SIT_FOR_CHECK, l->c.id, DIAL_MS);
		}
		break;
	case SIT_FOR_CHECK:
		if (error == 0) {
			if (l != NULL) {
				l->check = c->now;      /* (in doubt still) */
			}
			sitc_heard_calls(c, m, true);
			l = sitc_line_of(c, a->about);
		}
		if (l != NULL && (error != 0 || l->modem == 0)) {
			l->check = c->now;              /* (nobody can say what became of it: the radio goes off) */
			l->tried = 2;
		}
		break;
	case SIT_FOR_CENTRE:
		if (!c->text_busy) {
			break;
		}
		if (error == 0 && m->n == SIT_HEAD + SIT_CENTRE && m->m[12] >= 1 && m->m[12] <= 12) {
			memcpy(c->centre, m->m + 12, SIT_CENTRE);
			c->has_centre = true;
			sitc_text_out(c);
		} else if (!c->text_ims) {
			sitc_text_out(c);                    /* (the modem knows the card's) */
		} else {
			text_done(c, PHONE_REFUSED, 0, 0);
		}
		break;
	case SIT_FOR_TEXT:
		if (!c->text_busy) {
			break;
		}
		if (error < 0) {
			text_done(c, PHONE_UNCERTAIN, 0, 0);
		} else if (error > 0) {
			text_done(c, PHONE_REFUSED, (uint32_t)error, 0);
		} else if (m->n < 265) {
			c->broken++;
			text_done(c, PHONE_UNCERTAIN, 0, 0);
		} else {
			uint32_t cause = sit_get32(m->m + 261);

			text_done(c, cause == 0 ? PHONE_OK : PHONE_REFUSED, cause, m->m[12]);
		}
		break;
	default:
		break;
	}
}

void
sitc_heard(void *b, const uint8_t *message, uint32_t n, uint64_t now)
{
	struct sit_client *c = b;
	struct sit_message m;

	c->now = now;
	if (!c->here) {
		return;
	}
	if (!sit_parse(message, n, &m)) {
		c->broken++;
		return;
	}
	if (m.kind == SIT_SAID) {
		c->last_said = now;
		heard_said(c, &m);
		return;
	}
	for (uint32_t i = 0; i < SIT_ASKS; i++) {
		struct sit_ask a = c->asks[i];

		if (a.until != 0 && a.token == m.token && a.what == m.what) {
			c->asks[i].until = 0;
			answered(c, &a, m.error, &m);
			return;
		}
	}
	if (m.token > SIT_FIRST_TOKEN && m.token <= c->token) {
		c->late++;
	} else {
		c->strays++;                            /* (somebody else's: the kernel's own conversation has the same channel) */
	}
}

void
sitc_modem(void *b, bool here, uint64_t now)
{
	struct sit_client *c = b;

	c->now = now;
	c->here = here;
	sitc_forget(c);
	c->look = here ? LOOK_READY : 0;
	sitc_say(c, here ? "a modem" : "NO MODEM");
	sitc_changed(c);
}

/* what is to be looked at, a question each, never one twice at once */
static void
looks(struct sit_client *c)
{
	static const struct {
		uint32_t look;
		uint16_t what;
	} all[] = {
		{ LOOK_READY, SIT_RADIO_STATE }, { LOOK_CARD, SIT_SIM }, { LOOK_CALLS, SIT_CALLS }, { LOOK_PACKET, SIT_REG_PACKET },
		{ LOOK_VOICE, SIT_REG_VOICE }, { LOOK_OPERATOR, SIT_OPERATOR }, { LOOK_SIGNAL, SIT_SIGNAL }, { LOOK_DATA, SIT_DATA_LIST },
	};

	if (c->now >= c->next_look) {
		if (c->s.power == PHONE_STARTING) {
			c->look |= LOOK_READY;          /* (its one word that it is ready may have been said before this began) */
			c->next_look = c->now + SEARCH_LOOK_MS;
		} else {
			if (c->s.sim == PHONE_SIM_UNKNOWN) {
				c->look |= LOOK_CARD;
			}
			c->look |= c->s.power == PHONE_RADIO_ON ? LOOK_NETWORK : c->step == STEP_REGISTER ? LOOK_READY : 0;
			c->next_look = c->now + (sitc_registered(c) ? LOOK_MS : SEARCH_LOOK_MS);
		}
	}
	for (uint32_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		if ((c->look & all[i].look) != 0 && !sitc_open_question(c, all[i].what) &&
		    sitc_ask(c, all[i].what, SIT_HEAD, SIT_FOR_LOOK, 0, ANSWER_MS)) {
			c->look &= ~all[i].look;
		}
	}
}

void
sitc_tick(void *b, uint64_t now)
{
	struct sit_client *c = b;

	c->now = now;
	if (!c->here) {
		return;
	}
	for (uint32_t i = 0; i < SIT_ASKS; i++) {
		struct sit_ask a = c->asks[i];

		if (a.until != 0 && now >= a.until) {
			c->asks[i].until = 0;
			c->lost++;
			sitc_say(c, "no answer to %04x", a.what);
			answered(c, &a, -1, NULL);
		}
	}
	sitc_doubt(c);
	looks(c);
	if ((!c->want_radio || !c->cfg.radio) && c->s.power == PHONE_RADIO_ON && now >= c->off_again && !sitc_open_question(c, SIT_RADIO)) {
		sitc_say(c, "the radio is switched off");
		(void)sitc_ask_byte(c, SIT_RADIO, 1, 6, SIT_FOR_NOTHING);
		c->off_again = now + AGAIN_MS;
	}
	if (c->s.power >= PHONE_RADIO_OFF) {
		sitc_advance(c);
	}
}
