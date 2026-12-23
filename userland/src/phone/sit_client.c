/* SPDX-License-Identifier: MIT-0 */
/* sit_client.c: asking the modem, and what the user wants of it. See sit_client.h */
#include <stdarg.h>
#include <stdio.h>
#include "sit_internal.h"

void
sitc_say(struct sit_client *c, const char *format, ...)
{
	char line[200];
	va_list ap;

	va_start(ap, format);
	vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	c->host.log(c->host.arg, line);
}

void
sitc_changed(struct sit_client *c)
{
	bool there = c->s.reg == PHONE_REG_HOME || c->s.reg == PHONE_REG_ROAMING;
	bool circuit = c->reg_voice == PHONE_REG_HOME || c->reg_voice == PHONE_REG_ROAMING;

	c->s.voice = c->cfg.calls && c->s.power == PHONE_RADIO_ON && (c->ims.voice || circuit);
	c->s.sms = c->s.power == PHONE_RADIO_ON && (c->ims.texts || circuit || there);
	c->told.gen = c->s.gen;
	if (memcmp(&c->told, &c->s, sizeof(c->s)) != 0) {
		c->s.gen++;
		c->told = c->s;
		c->host.state(c->host.arg, &c->s);
	}
}

/* ---- asking ---- */

bool
sitc_open_question(const struct sit_client *c, uint16_t what)
{
	for (uint32_t i = 0; i < SIT_ASKS; i++) {
		if (c->asks[i].until != 0 && c->asks[i].what == what) {
			return true;
		}
	}
	return false;
}

/* c->question from SIT_HEAD on is what belongs to it, n bytes in all. False: it did not go out, and will not by itself */
bool
sitc_ask(struct sit_client *c, uint16_t what, uint32_t n, enum sit_why why, uint8_t about, uint32_t wait)
{
	struct sit_ask *a = NULL;
	bool sent;

	for (uint32_t i = 0; i < SIT_ASKS && a == NULL; i++) {
		a = c->asks[i].until == 0 ? &c->asks[i] : NULL;
	}
	sent = a != NULL && c->here && n <= SIT_QUESTION && sit_may_ask(what);
	if (sent) {
		c->token++;
		sit_head(c->question, what, n, c->token);
		sent = c->host.write(c->host.arg, c->question, n);
	}
	memset(c->question, 0, sizeof(c->question));    /* (a PIN, a number or a text may be in it) */
	if (sent) {
		*a = (struct sit_ask){ .token = c->token, .what = what, .why = (uint8_t)why, .about = about, .until = c->now + wait };
	}
	return sent;
}

bool
sitc_ask_byte(struct sit_client *c, uint16_t what, uint32_t value, uint32_t n, enum sit_why why)
{
	memset(c->question + SIT_HEAD, 0, n);
	sit_set32(c->question + SIT_HEAD, value);
	return sitc_ask(c, what, SIT_HEAD + n, why, 0, ANSWER_MS);
}

/* ---- what the user wants ---- */

static enum phone_result
sit_radio(void *b, bool on, uint64_t now)
{
	struct sit_client *c = b;

	c->now = now;
	if (on && !c->cfg.radio) {
		return PHONE_REFUSED;
	}
	if (!on && sitc_live_lines(c) != 0) {
		return PHONE_NOT_NOW;
	}
	c->want_radio = on;
	if (!on) {
		sitc_restart_steps(c, STEP_CARD);
		c->off_again = now;                     /* (the next tick says so, and again until it is) */
	}
	return PHONE_OK;
}

static enum phone_result
sit_pin(void *b, const char *digits, uint64_t now)
{
	struct sit_client *c = b;
	size_t n = strlen(digits);

	c->now = now;
	if (n < 4 || n > 8 || strspn(digits, "0123456789") != n) {
		return PHONE_BAD;                       /* (not sent: a wrong one costs a try, and this can only be wrong) */
	}
	if (c->s.sim != PHONE_SIM_PIN || sitc_open_question(c, SIT_PIN) || (c->look & LOOK_CARD) != 0 || sitc_open_question(c, SIT_SIM)) {
		return PHONE_NOT_NOW;
	}
	return sitc_ask(c, SIT_PIN, sit_put_pin(c->question, digits, &c->card), SIT_FOR_PIN, 0, ANSWER_MS) ? PHONE_OK : PHONE_NOT_NOW;
}

static enum phone_result
sit_dial(void *b, const char *number, uint8_t *id, uint64_t now)
{
	struct sit_client *c = b;
	struct sit_line *l;
	bool ims = c->ims.voice, sent;

	c->now = now;
	if (phone_is_emergency(number)) {
		sitc_say(c, "AN EMERGENCY NUMBER: not dialled, no emergency call can be made here");
		return PHONE_EMERGENCY;
	}
	if (!phone_number_ok(number)) {
		return PHONE_BAD;
	}
	if (!c->s.voice || sitc_live_lines(c) != 0 || (l = sitc_new_line(c, true, ims)) == NULL) {
		return PHONE_NOT_NOW;
	}
	sent = ims ? sitc_ask(c, SIT_IMS_DIAL, sit_put_ims_dial(c->question, number), SIT_FOR_DIAL, l->c.id, DIAL_MS) :
	    sitc_ask(c, SIT_DIAL, sit_put_dial(c->question, number), SIT_FOR_DIAL, l->c.id, DIAL_MS);
	if (!sent) {
		memset(l, 0, sizeof(*l));
		return PHONE_NOT_NOW;
	}
	l->check = now + DOUBT_MS;
	l->c.state = PHONE_CALL_DIALING;
	memcpy(l->c.number, number, strlen(number));
	*id = l->c.id;
	sitc_say(c, "call %u: dialled %s", l->c.id, ims ? "over IMS" : "as a circuit call");
	c->host.call(c->host.arg, &l->c);
	return PHONE_OK;
}

static enum phone_result
sit_answer(void *b, uint8_t id, uint64_t now)
{
	struct sit_client *c = b;
	struct sit_line *l = sitc_line_of(c, id);
	bool sent;

	c->now = now;
	if (l == NULL) {
		return PHONE_BAD;
	}
	if (l->answering) {
		return PHONE_OK;                        /* (a second tap: asked again, the modem refuses while the call comes up) */
	}
	/* the answer does not say which call: only with one there is it sure what it answers */
	if (l->c.state != PHONE_CALL_INCOMING || l->ending || sitc_live_lines(c) != 1) {
		return PHONE_NOT_NOW;
	}
	if (l->ims) {
		sit_set16(c->question + 12, 1);
		sit_set16(c->question + 14, 1);
		sit_set16(c->question + 16, 0);
		sent = sitc_ask(c, SIT_IMS_ANSWER, 18, SIT_FOR_ANSWER, id, DIAL_MS);
	} else {
		sent = sitc_ask(c, SIT_ANSWER, SIT_HEAD, SIT_FOR_ANSWER, id, DIAL_MS);
	}
	l->answering = sent;
	return sent ? PHONE_OK : PHONE_NOT_NOW;
}

static enum phone_result
sit_hang_up(void *b, uint8_t id, uint64_t now)
{
	struct sit_client *c = b;
	struct sit_line *l = sitc_line_of(c, id);

	c->now = now;
	return l == NULL ? PHONE_BAD : l->ending ? PHONE_OK : sitc_end_line(c, l);
}

static enum phone_result
sit_tone(void *b, uint8_t id, char digit, uint64_t now)
{
	struct sit_client *c = b;
	struct sit_line *l = sitc_line_of(c, id);

	c->now = now;
	if (l == NULL || !((digit >= '0' && digit <= '9') || digit == '*' || digit == '#')) {
		return PHONE_BAD;
	}
	if (l->c.state != PHONE_CALL_ACTIVE || l->modem == 0) {
		return PHONE_NOT_NOW;
	}
	if (!l->ims) {
		return PHONE_UNSUPPORTED;               /* (how a circuit call's tone is asked for is not known) */
	}
	c->question[12] = l->modem;
	c->question[13] = 0;
	c->question[14] = (uint8_t)digit;
	return sitc_ask(c, SIT_IMS_TONE, 15, SIT_FOR_NOTHING, id, DIAL_MS) ? PHONE_OK : PHONE_NOT_NOW;
}

static enum phone_result
sit_mute(void *b, bool on, uint64_t now)
{
	struct sit_client *c = b;

	c->now = now;
	if (sitc_live_lines(c) == 0) {
		return PHONE_NOT_NOW;
	}
	if (!sitc_ask_byte(c, SIT_MUTE, on ? 1 : 0, 4, SIT_FOR_NOTHING)) {
		return PHONE_NOT_NOW;
	}
	c->muted = on;
	return PHONE_OK;
}

static enum phone_result
sit_send_text(void *b, uint32_t tag, const uint8_t *tpdu, uint32_t n, uint64_t now)
{
	struct sit_client *c = b;

	c->now = now;
	if (n < 5 || n > PHONE_TPDU) {
		return PHONE_BAD;
	}
	if (!c->s.sms || c->text_busy) {
		return PHONE_NOT_NOW;
	}
	c->text_busy = true;
	c->text_ims = c->ims.texts;
	c->text_tag = tag;
	c->text_n = n;
	memcpy(c->text, tpdu, n);
	if (c->has_centre) {
		sitc_text_out(c);
	} else if (!sitc_ask(c, SIT_TEXT_CENTRE, SIT_HEAD, SIT_FOR_CENTRE, 0, ANSWER_MS)) {
		c->text_busy = false;
		return PHONE_NOT_NOW;
	}
	return PHONE_OK;
}

static const struct phone_state *
sit_state(void *b)
{
	return &((struct sit_client *)b)->s;
}

static const struct phone_call *
sit_call(void *b, unsigned i)
{
	struct sit_client *c = b;

	for (uint32_t k = 0; k < PHONE_CALLS; k++) {
		if (c->lines[k].c.id != 0 && i-- == 0) {
			return &c->lines[k].c;
		}
	}
	return NULL;
}

void
sit_client_init(struct sit_client *c, const struct sit_config *cfg, const struct phone_host *host)
{
	memset(c, 0, sizeof(*c));
	c->cfg = *cfg;
	c->host = *host;
	c->want_radio = cfg->radio;
	c->token = SIT_FIRST_TOKEN;
	if (c->cfg.apn[0] != 0 && !sit_apn_ok(c->cfg.apn)) {
		sitc_say(c, "the access point's name is not one: no data");
		c->cfg.apn[0] = 0;
	}
	if (c->cfg.ims && !sit_apn_ok(c->cfg.ims_apn)) {
		c->cfg.ims = false;
	}
	sitc_forget(c);
}

const struct phone_backend sit_backend = {
	.name = "SIT", .heard = sitc_heard, .modem = sitc_modem, .tick = sitc_tick, .radio = sit_radio, .pin = sit_pin, .dial = sit_dial,
	.answer = sit_answer, .hang_up = sit_hang_up, .tone = sit_tone, .mute = sit_mute, .send_text = sit_send_text, .state = sit_state, .call = sit_call,
};
