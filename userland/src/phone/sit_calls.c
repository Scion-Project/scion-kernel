/* SPDX-License-Identifier: MIT-0 */
/* sit_calls.c: the SIT client's calls. See sit_client.h */
#include "sit_internal.h"

struct sit_line *
sitc_line_of(struct sit_client *c, uint8_t id)
{
	for (uint32_t i = 0; id != 0 && i < PHONE_CALLS; i++) {
		if (c->lines[i].c.id == id) {
			return &c->lines[i];
		}
	}
	return NULL;
}

struct sit_line *
sitc_new_line(struct sit_client *c, bool outgoing, bool ims)
{
	for (uint32_t i = 0; i < PHONE_CALLS; i++) {
		struct sit_line *l = &c->lines[i];

		if (l->c.id == 0) {
			do {
				c->last_id++;
			} while (c->last_id == 0 || sitc_line_of(c, c->last_id) != NULL);
			*l = (struct sit_line){ .c = { .id = c->last_id, .outgoing = outgoing }, .ims = ims };
			return l;
		}
	}
	return NULL;
}

uint32_t
sitc_live_lines(const struct sit_client *c)
{
	uint32_t n = 0;

	for (uint32_t i = 0; i < PHONE_CALLS; i++) {
		n += c->lines[i].c.id != 0;
	}
	return n;
}

void
sitc_line_ended(struct sit_client *c, struct sit_line *l, enum phone_call_end end)
{
	struct phone_call last = l->c;
	bool known = !l->astray;                        /* (one the user never saw does not end for him either) */

	last.state = PHONE_CALL_ENDED;
	last.end = (uint8_t)end;
	memset(l, 0, sizeof(*l));
	if (known) {
		c->host.call(c->host.arg, &last);
	}
	memset(last.number, 0, sizeof(last.number));
	if (c->muted && sitc_live_lines(c) == 0) {      /* (the next call would begin without the user's voice) */
		c->muted = false;
		(void)sitc_ask_byte(c, SIT_MUTE, 0, 4, SIT_FOR_NOTHING);
	}
	for (uint32_t i = 0; sitc_live_lines(c) == 1 && i < PHONE_CALLS; i++) {
		struct sit_line *other = &c->lines[i];

		if (other->c.id != 0 && other->c.state == PHONE_CALL_WAITING && !other->ending) {
			other->c.state = PHONE_CALL_INCOMING;   /* (now it is the only one, and can be answered) */
			c->host.call(c->host.arg, &other->c);
		}
	}
}

static void
line_state(struct sit_client *c, struct sit_line *l, uint8_t state)
{
	static const uint8_t ours[] = { PHONE_CALL_ACTIVE, PHONE_CALL_HELD, PHONE_CALL_DIALING, PHONE_CALL_ALERTING, PHONE_CALL_INCOMING,
		PHONE_CALL_WAITING };

	if (state == 4 || state == 5) {
		state = sitc_live_lines(c) > 1 ? 5 : 4;
	}
	if (!l->ending) {
		l->check = 0;
	}
	if (l->c.state != ours[state]) {
		l->c.state = ours[state];
		if (!l->astray) {
			c->host.call(c->host.arg, &l->c);
		}
	}
}

/* a caller's number as the network says it: digits, or a SIP or tel address that begins with them. Anything else: not known */
static void
take_number(char out[PHONE_NUMBER], const uint8_t *p, uint32_t n)
{
	uint32_t at = 0, k = 0;

	memset(out, 0, PHONE_NUMBER);
	if (n > 4 && (memcmp(p, "sip:", 4) == 0 || memcmp(p, "tel:", 4) == 0)) {
		at = 4;
	}
	for (; at < n && k < PHONE_NUMBER - 1; at++) {
		uint8_t d = p[at];

		if ((d >= '0' && d <= '9') || d == '*' || d == '#' || (d == '+' && k == 0)) {
			out[k++] = (char)d;
		} else if (d == '@' || d == ';' || d == 0) {
			return;
		} else {
			break;
		}
	}
	if (at < n) {                                   /* (a name, or too long to be a number: half of it would be another one) */
		memset(out, 0, PHONE_NUMBER);
	}
}

enum phone_result
sitc_end_line(struct sit_client *c, struct sit_line *l)
{
	bool ims = l->ims != (l->tried == 1 && l->astray);        /* (the second time: the other way, for one this program only found) */

	l->ending = true;
	l->check = c->now + DOUBT_MS;
	if (l->modem == 0) {
		return PHONE_OK;                        /* (as soon as the modem has said its number for it) */
	}
	l->tried++;
	if (ims) {
		uint8_t *q = c->question + SIT_HEAD;

		q[0] = l->modem;
		q[1] = 1;
		q[2] = 0;
		return sitc_ask(c, SIT_IMS_HANG_UP, 15, SIT_FOR_HANG_UP, l->c.id, DIAL_MS) ? PHONE_OK : PHONE_NOT_NOW;
	}
	sit_set32(c->question + 12, l->modem);
	sit_set32(c->question + 16, 1);
	return sitc_ask(c, SIT_HANG_UP, 20, SIT_FOR_HANG_UP, l->c.id, DIAL_MS) ? PHONE_OK : PHONE_NOT_NOW;
}

static void
modem_numbered(struct sit_client *c, struct sit_line *l, uint8_t modem)
{
	l->modem = modem;
	if (l->ending) {
		(void)sitc_end_line(c, l);                   /* (hung up before it had a number) */
	}
}

/* the line of the modem's call, or the one that was dialled last and has no number yet */
static struct sit_line *
line_of_modem(struct sit_client *c, uint8_t modem, bool ims, bool incoming)
{
	struct sit_line *dialled = NULL;

	for (uint32_t i = 0; i < PHONE_CALLS; i++) {
		struct sit_line *l = &c->lines[i];

		if (l->c.id == 0 || l->ims != ims) {
			continue;
		}
		if (l->modem == modem) {
			return l;
		}
		if (l->modem == 0 && l->c.outgoing) {
			dialled = l;
		}
	}
	if (dialled != NULL && !incoming) {
		modem_numbered(c, dialled, modem);
		return dialled;
	}
	return NULL;
}

/* somebody calls */
void
sitc_line_rings(struct sit_client *c, const struct sit_call *k, bool ims)
{
	struct sit_line *l;
	bool others = sitc_live_lines(c) != 0;

	if (line_of_modem(c, k->id, ims, true) != NULL || k->id == 0) {
		return;
	}
	if (!k->voice || !c->cfg.calls || (l = sitc_new_line(c, false, ims)) == NULL) {
		sitc_say(c, "a call that is not taken here (%s): left to ring out", k->voice ? "calls are off, or too many" : "not voice");
		return;
	}
	l->modem = k->id;
	take_number(l->c.number, k->number, k->digits);
	l->c.state = others ? PHONE_CALL_WAITING : PHONE_CALL_INCOMING;
	sitc_say(c, "call %u: it rings%s", l->c.id, others ? ", while there is another: it can only be refused" : "");
	c->host.call(c->host.arg, &l->c);
}

/*
 * A call that goes on and that nobody here knows: from before this program began, or one whose dialling was given up. Nobody could
 * see it or end it, and it hears: it is ended.
 */
static void
line_astray(struct sit_client *c, const struct sit_call *k, bool ims)
{
	struct sit_line *l = sitc_new_line(c, !k->incoming, ims);

	if (l != NULL) {
		l->modem = k->id;
		l->astray = true;
		l->c.state = PHONE_CALL_ACTIVE;
		sitc_say(c, "call %u: nobody here knows it: ended", l->c.id);
		(void)sitc_end_line(c, l);
	}
}

void
sitc_heard_ims_call(struct sit_client *c, const struct sit_message *m)
{
	struct sit_call k;
	struct sit_line *l;

	if (!sit_read_ims_call(m, &k) || !k.voice) {
		c->broken++;
		return;
	}
	l = line_of_modem(c, k.id, true, k.state == 4 || k.state == 5);
	if (l == NULL) {
		if (k.state == 4 || k.state == 5) {
			sitc_line_rings(c, &k, true);        /* (its ring got lost: without the number) */
		} else if (k.state != 6 && k.id != 0) {
			line_astray(c, &k, true);
		}
		return;
	}
	if (k.state == 6) {
		sitc_say(c, "call %u: ended, cause %u", l->c.id, k.cause);
		sitc_line_ended(c, l, k.cause == 16 || l->ending ? PHONE_END_NORMAL : PHONE_END_FAILED);
	} else {
		line_state(c, l, k.state);
	}
}

/* the modem's own list. `check`: asked because a call is in doubt; then an IMS call the list does not have is gone too */
void
sitc_heard_calls(struct sit_client *c, const struct sit_message *m, bool check)
{
	uint32_t count, size;
	bool there[PHONE_CALLS] = { false };

	if (!sit_read_calls(m, &count, &size)) {
		c->broken++;
		return;
	}
	for (uint32_t i = 0; i < count; i++) {
		struct sit_call k;
		struct sit_line *l;

		if (!sit_read_call(m->m + 16 + i * size, &k)) {
			c->broken++;
			continue;
		}
		if ((l = line_of_modem(c, k.id, false, k.incoming)) == NULL && (l = line_of_modem(c, k.id, true, k.incoming)) == NULL) {
			if (k.incoming && (k.state == 4 || k.state == 5)) {
				sitc_line_rings(c, &k, false);
				l = line_of_modem(c, k.id, false, true);
			} else {
				line_astray(c, &k, false);
				l = line_of_modem(c, k.id, false, true);
			}
		}
		if (l != NULL) {
			there[l - c->lines] = true;
			if (!l->ims) {
				line_state(c, l, k.state);
			}
		}
	}
	for (uint32_t i = 0; i < PHONE_CALLS; i++) {
		struct sit_line *l = &c->lines[i];

		if (l->c.id == 0 || there[i] || (l->ims && (!check || l->check == 0 || c->now < l->check)) || (l->modem == 0 && !check)) {
			continue;
		}
		sitc_say(c, "call %u: the modem does not have it any more", l->c.id);
		sitc_line_ended(c, l, l->c.state == PHONE_CALL_ACTIVE || l->tried != 0 ? PHONE_END_NORMAL : PHONE_END_FAILED);
	}
}

/* A call that nobody has said a word about for too long. In the end the radio goes off: a call the user cannot end hears him */
void
sitc_doubt(struct sit_client *c)
{
	for (uint32_t i = 0; i < PHONE_CALLS; i++) {
		struct sit_line *l = &c->lines[i];

		if (l->c.id == 0 || l->check == 0 || c->now < l->check || sitc_open_question(c, SIT_CALLS)) {
			continue;
		}
		if (l->ending && l->tried >= 2) {
			sitc_say(c, "call %u: its end was asked for twice and never said: THE RADIO GOES OFF", l->c.id);
			sitc_line_ended(c, l, PHONE_END_LOST);
			c->want_radio = false;
		} else if (l->ending && l->modem != 0) {
			sitc_say(c, "call %u: its end was not said: asked for again", l->c.id);
			(void)sitc_end_line(c, l);
		} else {
			sitc_say(c, "call %u: nothing said about it: the modem's list is asked for", l->c.id);
			if (sitc_ask(c, SIT_CALLS, SIT_HEAD, SIT_FOR_CHECK, l->c.id, DIAL_MS)) {
				l->ending = true;       /* (if it is there, it is one nobody could follow: ended) */
			}
		}
	}
}
