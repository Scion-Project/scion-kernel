/* SPDX-License-Identifier: MIT-0 */
/* phone_texts.c: the texts of phone_service.h: kept, put together, handed over; cut, sent, reported */
#include <stdio.h>
#include "phone_service_internal.h"

#define PARTS_WAIT_S    (12 * 3600)             /* a long text whose other parts do not come: what there is, is shown */
#define SEND_WAIT_MS    (5u * 60u * 1000u)      /* no service: a text waits so long and has failed then */
#define UNSEEN_MS       180000u                 /* a text nobody has taken: the user is told that there is one */
#define UNREADABLE      "(A message came that this phone cannot read.)"

/* ---- what comes ---- */

static uint64_t
look_of(const uint8_t *p, uint32_t n)
{
	uint64_t h = 0xcbf29ce484222325u;               /* (FNV-1a) */

	for (uint32_t i = 0; i < n; i++) {
		h = (h ^ p[i]) * 0x100000001b3u;
	}
	return h | 1;
}

static uint32_t
add_text(char *out, uint32_t at, uint32_t room, const char *text)
{
	size_t n = strlen(text);

	if (at + n < room) {
		memcpy(out + at, text, n + 1);
		at += (uint32_t)n;
	}
	return at;
}

/* the text that part `w` belongs to: handed over if it is all there, or has waited long enough, or `as_it_is` */
static void
hand_over(struct phone_service *s, struct phone_waiting *w, bool as_it_is)
{
	struct phone_waiting *of[256] = { NULL };
	struct sms_in first, in;
	uint32_t have = 1, id = w->id, at = 0;
	int64_t oldest = w->arrived;
	char from[2 * SMS_ADDRESS + 2];
	bool gap = false;

	sms_read(w->pdu, w->n, &first);
	of[first.part] = w;
	for (uint32_t i = 0; first.parts > 1 && i < PHONE_WAITING; i++) {
		struct phone_waiting *o = &s->waiting[i];

		if (o->id == 0 || o->group != 0 || o == w) {
			continue;
		}
		sms_read(o->pdu, o->n, &in);
		if (in.kind != SMS_A_TEXT || in.parts != first.parts || in.together != first.together || strcmp(in.from, first.from) != 0 ||
		    of[in.part] != NULL) {
			continue;
		}
		of[in.part] = o;
		have++;
		id = o->id < id ? o->id : id;
		oldest = o->arrived < oldest ? o->arrived : oldest;
	}
	if (have < first.parts && !as_it_is && (s->wall == 0 || s->wall - oldest < PARTS_WAIT_S)) {
		return;
	}
	s->text[0] = 0;
	for (uint32_t i = 1; i <= first.parts; i++) {
		if (of[i] == NULL) {
			at = gap ? at : add_text(s->text, at, sizeof(s->text) - 200, "(...)");
			gap = true;
			continue;
		}
		gap = false;
		of[i]->group = id;
		sms_read(of[i]->pdu, of[i]->n, &in);
		at = add_text(s->text, at, sizeof(s->text) - 200, in.kind == SMS_BROKEN ? UNREADABLE : in.text);
	}
	phones_hex(from, first.from);
	snprintf(s->out, sizeof(s->out), "M %u %lld %s ", id, (long long)(first.time != 0 ? first.time : oldest), from);
	phones_hex(s->out + strlen(s->out), s->text);
	phones_tell(s, PHONE_FOR_TEXTS, s->out);
	memset(s->out, 0, strlen(s->out));
	memset(s->text, 0, at);
}

static void
hand_over_all(struct phone_service *s)
{
	for (uint32_t i = 0; phones_anybody(s, PHONE_FOR_TEXTS) && i < PHONE_WAITING; i++) {
		if (s->waiting[i].id != 0 && s->waiting[i].group == 0) {
			hand_over(s, &s->waiting[i], false);
		}
	}
}

void
phones_texts_again(struct phone_service *s)
{
	for (uint32_t i = 0; i < PHONE_WAITING; i++) {
		s->waiting[i].group = 0;
	}
	hand_over_all(s);
}

void
phones_text_taken(struct phone_service *s, uint32_t id)
{
	for (uint32_t i = 0; id != 0 && i < PHONE_WAITING; i++) {
		if (s->waiting[i].id != 0 && s->waiting[i].group == id) {
			s->host.forget(s->host.arg, s->waiting[i].id);
			memset(&s->waiting[i], 0, sizeof(s->waiting[i]));
		}
	}
}

static struct phone_waiting *
free_place(struct phone_service *s)
{
	for (uint32_t i = 0; i < PHONE_WAITING; i++) {
		if (s->waiting[i].id == 0) {
			return &s->waiting[i];
		}
	}
	return NULL;
}

/*
 * Every place is taken. Parts whose others do not come hold theirs for half a day, and anybody can send such parts: the oldest text of
 * that kind is shown as it is, so that its place is free when the network says the new one again.
 */
static void
make_room(struct phone_service *s)
{
	struct phone_waiting *oldest = NULL;

	for (uint32_t i = 0; phones_anybody(s, PHONE_FOR_TEXTS) && i < PHONE_WAITING; i++) {
		struct phone_waiting *w = &s->waiting[i];

		oldest = w->group == 0 && (oldest == NULL || w->id < oldest->id) ? w : oldest;
	}
	if (oldest != NULL) {
		hand_over(s, oldest, true);
	}
}

/* Messages takes no texts, or does not run: the user has to know that there is one he cannot see. Once */
static void
say_waiting(struct phone_service *s)
{
	bool waits = false;

	for (uint32_t i = 0; i < PHONE_WAITING; i++) {
		waits = waits || (s->waiting[i].id != 0 && (s->waiting[i].group != 0 || !phones_anybody(s, PHONE_FOR_TEXTS)));
	}
	s->waits = !waits ? 0 : s->waits != 0 ? s->waits : s->now;
	if (waits && !s->said_waiting && s->now - s->waits >= UNSEEN_MS) {
		s->said_waiting = true;
		s->host.notice(s->host.arg, PHONE_SAY_TEXTS_WAIT, 0);
	}
}

void
phone_service_kept(struct phone_service *s, uint32_t id, const uint8_t *pdu, uint32_t n, int64_t arrived)
{
	struct phone_waiting *w = free_place(s);

	if (w != NULL && id != 0 && n != 0 && n <= sizeof(w->pdu)) {
		*w = (struct phone_waiting){ .id = id, .n = n, .arrived = arrived };
		memcpy(w->pdu, pdu, n);
		s->taken[s->taken_at++ % 16] = look_of(pdu, n);
	}
}

static bool
ends_alike(const char *a, const char *b)
{
	size_t n = strlen(a), m = strlen(b), k = n < m ? n : m;

	k = k < 7 ? k : 7;                              /* (one with the country's code, one without) */
	return k != 0 && strcmp(a + n - k, b + m - k) == 0;
}

static void
report_came(struct phone_service *s, const struct sms_in *in)
{
	struct phone_sent *of = NULL;
	uint32_t part = 0;
	char line[40];

	for (uint32_t i = 0; i < PHONE_SENT; i++) {
		for (uint32_t k = 0; k < s->sent[i].parts; k++) {
			struct phone_sent *t = &s->sent[i];

			if (t->order != 0 && !t->there[k] && t->reference[k] == in->reference && ends_alike(t->number, in->from) &&
			    (of == NULL || t->order > of->order)) {
				of = t;
				part = k;
			}
		}
	}
	if (of == NULL || (in->status >= 0x20 && in->status < 0x40)) {
		return;                                 /* (whose it is is not known any more, or: it is still tried) */
	}
	of->there[part] = true;
	if (in->status < 0x20) {
		for (uint32_t k = 0; k < of->parts; k++) {
			if (!of->there[k]) {
				return;
			}
		}
	}
	snprintf(line, sizeof(line), "V %u %s", of->tag, in->status < 0x20 ? "ok" : "no");
	s->host.line(s->host.arg, of->client, line);
	of->order = 0;
}

/* the back end has one. True: the network may forget it */
bool
phones_text_came(void *arg, const uint8_t *pdu, uint32_t n)
{
	struct phone_service *s = arg;
	struct phone_waiting *w;
	struct sms_in in;
	uint64_t look;
	uint32_t id;

	/* more than a text can have: refused, the network would say it for ever. What is over is left, and the rest is a text like any other */
	n = n < sizeof(w->pdu) ? n : sizeof(w->pdu);
	look = look_of(pdu, n);
	sms_read(pdu, n, &in);
	if (in.kind == SMS_A_REPORT) {
		report_came(s, &in);
		return true;
	}
	if (in.kind == SMS_SILENT || in.kind == SMS_NOT_TEXT) {
		phones_say(s, "a message that is no text (%s): taken, not shown", in.kind == SMS_SILENT ? "a silent one" : "for a program");
		return true;
	}
	for (uint32_t i = 0; i < 16; i++) {
		if (s->taken[i] == look) {
			phones_say(s, "a text that came before: taken again, shown once");
			return true;
		}
	}
	if ((w = free_place(s)) == NULL) {
		phones_say(s, "%u texts wait and nobody takes them: no more until then", PHONE_WAITING);
		make_room(s);
		return false;
	}
	if ((id = s->host.keep(s->host.arg, pdu, n)) == 0) {
		phones_say(s, "a text COULD NOT BE KEPT");
		return false;
	}
	*w = (struct phone_waiting){ .id = id, .n = n, .arrived = s->wall };
	memcpy(w->pdu, pdu, n);
	s->taken[s->taken_at++ % 16] = look;
	if (phones_anybody(s, PHONE_FOR_TEXTS)) {
		hand_over(s, w, false);
	}
	return true;
}

/* ---- what is sent ---- */

static void
result(struct phone_service *s, uint32_t client, uint32_t tag, const char *what, uint32_t cause)
{
	char line[60];

	snprintf(line, sizeof(line), "R %u %s %u", tag, what, cause);
	if (client < PHONE_CLIENTS && (s->is[client] & PHONE_FOR_TEXTS) != 0) {
		s->host.line(s->host.arg, client, line);
	}
}

void
phones_text_to_send(struct phone_service *s, uint32_t client, uint32_t tag, const char *number, const char *hex)
{
	struct phone_sending *t = NULL;

	for (uint32_t i = 0; i < PHONE_SENDING && t == NULL; i++) {
		t = s->sending[i].order == 0 ? &s->sending[i] : NULL;
	}
	if (phone_is_emergency(number)) {
		s->host.notice(s->host.arg, PHONE_SAY_NO_EMERGENCY, 0);
		result(s, client, tag, "no", 0);
		return;
	}
	if (t == NULL || !phone_number_ok(number) || !phones_unhex(t->text, sizeof(t->text), hex) || (t->parts = (uint8_t)sms_parts(t->text)) == 0) {
		result(s, client, tag, "no", 0);
		return;
	}
	t->tag = tag;
	t->client = (uint8_t)client;
	t->order = ++s->order;
	t->out = false;
	t->part = 1;
	t->together = s->together++;
	t->until = s->now + SEND_WAIT_MS;
	snprintf(t->number, sizeof(t->number), "%s", number);
}

static void
done(struct phone_service *s, struct phone_sending *t, const char *what, uint32_t cause)
{
	result(s, t->client, t->tag, what, cause);
	memset(t, 0, sizeof(*t));
}

void
phones_text_sent(void *arg, uint32_t tag, enum phone_result r, uint32_t cause, uint8_t reference)
{
	struct phone_service *s = arg;

	for (uint32_t i = 0; i < PHONE_SENDING; i++) {
		struct phone_sending *t = &s->sending[i];

		if (t->order == 0 || !t->out || t->wire != tag) {
			continue;
		}
		t->out = false;
		if (r == PHONE_UNCERTAIN) {
			done(s, t, "unknown", 0);       /* (never sent again by itself: it may be there) */
		} else if (r != PHONE_OK && r != PHONE_NOT_NOW) {
			done(s, t, "no", cause);
		} else if (r == PHONE_OK) {
			t->reference[t->part - 1] = reference;
			t->until = s->now + SEND_WAIT_MS;
			if (++t->part > t->parts) {
				struct phone_sent *place = &s->sent[0];

				for (uint32_t k = 1; k < PHONE_SENT; k++) {
					place = s->sent[k].order < place->order ? &s->sent[k] : place;
				}
				*place = (struct phone_sent){ .tag = t->tag, .order = t->order, .client = t->client, .parts = t->parts };
				memcpy(place->reference, t->reference, sizeof(place->reference));
				memcpy(place->number, t->number, sizeof(place->number));
				done(s, t, "ok", 0);
			}
		}
		return;
	}
}

void
phones_texts_gone(struct phone_service *s, uint32_t client)
{
	for (uint32_t i = 0; i < PHONE_SENT; i++) {
		if (s->sent[i].client == client) {
			s->sent[i].order = 0;           /* (another program will have this place) */
		}
	}
	for (uint32_t i = 0; i < PHONE_SENDING; i++) {
		if (s->sending[i].client == client) {
			s->sending[i].client = PHONE_CLIENTS;   /* (it still goes: the user has sent it) */
		}
	}
}

void
phones_texts_tick(struct phone_service *s)
{
	struct phone_sending *next = NULL;

	say_waiting(s);
	if (s->now >= s->next_look) {                   /* (parts that have waited long enough) */
		s->next_look = s->now + 60000;
		hand_over_all(s);
	}
	for (uint32_t i = 0; i < PHONE_SENDING; i++) {
		struct phone_sending *t = &s->sending[i];

		if (t->order != 0 && t->out) {
			return;                         /* (one after the other) */
		}
		next = t->order != 0 && (next == NULL || t->order < next->order) ? t : next;
	}
	if (next != NULL) {
		uint8_t pdu[SMS_TPDU];
		uint32_t n = sms_write(next->number, next->text, next->part, next->together, true, pdu);
		uint32_t wire = ++s->order;
		enum phone_result r;

		next->wire = wire;
		next->out = true;                       /* (its end may be said before this returns) */
		r = n == 0 ? PHONE_BAD : s->modem->send_text(s->b, wire, pdu, n, s->now);
		memset(pdu, 0, sizeof(pdu));
		if (r == PHONE_OK || next->wire != wire) {
			return;
		}
		next->out = false;
		if (r != PHONE_NOT_NOW || s->now >= next->until) {
			phones_say(s, "a text could not be sent (%u)", r);
			done(s, next, "no", 0);
		}
	}
}
