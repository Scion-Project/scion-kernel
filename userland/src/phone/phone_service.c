/* SPDX-License-Identifier: MIT-0 */
/* phone_service.c: see phone_service.h. The texts are phone_texts.c's */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include "phone_service_internal.h"

#define ALONE_MS        15000u

void
phones_say(struct phone_service *s, const char *format, ...)
{
	char line[200];
	va_list ap;

	va_start(ap, format);
	vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	s->host.log(s->host.arg, line);
}

void
phones_tell(struct phone_service *s, uint8_t whom, const char *line)
{
	for (uint32_t i = 0; i < PHONE_CLIENTS; i++) {
		if ((s->is[i] & whom) != 0) {
			s->host.line(s->host.arg, i, line);
		}
	}
}

bool
phones_anybody(const struct phone_service *s, uint8_t what)
{
	for (uint32_t i = 0; i < PHONE_CLIENTS; i++) {
		if ((s->is[i] & what) != 0) {
			return true;
		}
	}
	return false;
}

void
phones_hex(char *out, const char *text)
{
	static const char digit[] = "0123456789abcdef";

	if (text[0] == 0) {
		*out++ = '-';
	}
	for (; text[0] != 0; text++) {
		*out++ = digit[(uint8_t)text[0] >> 4];
		*out++ = digit[text[0] & 15];
	}
	*out = 0;
}

bool
phones_unhex(char *out, uint32_t room, const char *hex)
{
	uint32_t n = 0;

	if (strcmp(hex, "-") == 0) {
		out[0] = 0;
		return true;
	}
	for (; hex[0] != 0; hex += 2) {
		uint32_t v = 0;

		for (uint32_t i = 0; i < 2; i++) {
			char c = hex[i];

			v = v << 4 | (uint32_t)(c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 16);
			if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
				return false;
			}
		}
		if (v == 0 || n + 1 >= room) {
			return false;
		}
		out[n++] = (char)v;
	}
	out[n] = 0;
	return true;
}

static const char *
name_of(enum phone_result r)
{
	static const char *const name[] = { "ok", "bad", "not-now", "unsupported", "refused", "unknown", "wrong-pin", "emergency" };

	return name[r];
}

/* ---- what the back end says ---- */

static void
state_line(struct phone_service *s, char *out, uint32_t room)
{
	const struct phone_state *p = s->modem->state(s->b);
	char name[2 * sizeof(p->network) + 2];

	phones_hex(name, p->network);
	snprintf(out, room, "S %u %u %u %u %d %d %d %d %d %d %d %s %s", p->power, p->sim, p->reg, p->tech, p->bars, p->dbm, p->pin_tries, p->puk_tries,
	    p->voice, p->sms, p->data.up, p->oper[0] != 0 ? p->oper : "-", name);
}

static void
call_line(const struct phone_call *c, char *out, uint32_t room)
{
	snprintf(out, room, "C %u %u %d %u %s", c->id, c->state, c->outgoing, c->end, c->number[0] != 0 ? c->number : "-");
}

static bool
from_modem_write(void *arg, const uint8_t *message, uint32_t n)
{
	struct phone_service *s = arg;

	return s->host.write(s->host.arg, message, n);
}

static void
from_modem_state(void *arg, const struct phone_state *p)
{
	struct phone_service *s = arg;
	char line[256];

	state_line(s, line, sizeof(line));
	phones_tell(s, PHONE_FOR_CALLS | PHONE_FOR_TEXTS | PHONE_FOR_TOOL, line);
	if (p->power == PHONE_RADIO_ON && !s->warned) {
		s->warned = true;                       /* (from here on it looks like a telephone) */
		s->host.notice(s->host.arg, PHONE_SAY_NO_EMERGENCY, 0);
	}
	if (p->sim == PHONE_SIM_PIN && (s->was_sim != PHONE_SIM_PIN || p->pin_tries < s->was_tries)) {
		s->host.notice(s->host.arg, s->was_sim == PHONE_SIM_PIN ? PHONE_SAY_PIN_WRONG : PHONE_SAY_PIN, p->pin_tries);
	} else if (p->sim == PHONE_SIM_PUK && s->was_sim != PHONE_SIM_PUK) {
		s->host.notice(s->host.arg, PHONE_SAY_PUK, p->puk_tries);
	}
	if (p->sim != PHONE_SIM_UNKNOWN) {
		s->was_sim = p->sim;
		s->was_tries = p->pin_tries;
	}
}

static void
from_modem_call(void *arg, const struct phone_call *c)
{
	struct phone_service *s = arg;
	char line[128];

	call_line(c, line, sizeof(line));
	phones_tell(s, PHONE_FOR_CALLS, line);
	if (c->end == PHONE_END_LOST && s->modem->state(s->b)->power == PHONE_RADIO_ON) {
		s->host.notice(s->host.arg, PHONE_SAY_RADIO_OFF, 0);    /* (the modem would not end it: phone.h) */
	}
}

static void
from_modem_pin(void *arg, enum phone_result r)
{
	struct phone_service *s = arg;
	char line[40];

	snprintf(line, sizeof(line), "F P %s", name_of(r));
	if (s->pin_from != 0 && s->is[s->pin_from - 1] == PHONE_FOR_TOOL) {
		s->host.line(s->host.arg, s->pin_from - 1u, line);
	}
	s->pin_from = 0;
}

static void
from_modem_log(void *arg, const char *line)
{
	struct phone_service *s = arg;

	s->host.log(s->host.arg, line);
}

struct phone_host
phone_service_host(struct phone_service *s)
{
	return (struct phone_host){ .arg = s, .write = from_modem_write, .state = from_modem_state, .call = from_modem_call, .text = phones_text_came,
		.text_sent = phones_text_sent, .pin = from_modem_pin, .log = from_modem_log };
}

void
phone_service_init(struct phone_service *s, const struct phone_backend *modem, void *b, const struct phone_service_host *host)
{
	memset(s, 0, sizeof(*s));
	s->modem = modem;
	s->b = b;
	s->host = *host;
}

/* ---- the programs ---- */

void
phone_service_client(struct phone_service *s, uint32_t client, uint8_t may)
{
	s->may[client] = may;
	s->is[client] = 0;
}

void
phone_service_gone(struct phone_service *s, uint32_t client, uint64_t now)
{
	s->now = now;
	s->may[client] = s->is[client] = 0;
	if (s->pin_from == client + 1) {
		s->pin_from = 0;
	}
	phones_texts_gone(s, client);
}

static void
hello(struct phone_service *s, uint32_t client, const char *what)
{
	uint8_t is = strcmp(what, "calls") == 0 ? PHONE_FOR_CALLS : strcmp(what, "texts") == 0 ? PHONE_FOR_TEXTS :
	    strcmp(what, "tool") == 0 ? PHONE_FOR_TOOL : 0;
	const struct phone_call *c;
	char line[256];

	if (s->is[client] != 0 || (is & s->may[client]) == 0) {
		phones_say(s, "a program asked to be what it may not be");
		return;
	}
	s->is[client] = is;
	state_line(s, line, sizeof(line));
	s->host.line(s->host.arg, client, line);
	for (unsigned i = 0; is == PHONE_FOR_CALLS && (c = s->modem->call(s->b, i)) != NULL; i++) {
		call_line(c, line, sizeof(line));
		s->host.line(s->host.arg, client, line);
	}
	if (is == PHONE_FOR_TEXTS) {
		phones_texts_again(s);
	}
}

/* a number from 0 to most, and nothing after it */
static bool
number(const char *p, uint32_t most, uint32_t *out)
{
	char *end;
	unsigned long long v;

	if (p == NULL || p[0] < '0' || p[0] > '9' || strlen(p) > 10) {
		return false;
	}
	v = strtoull(p, &end, 10);
	*out = (uint32_t)v;
	return end[0] == 0 && v <= most;
}

static void
answer_to(struct phone_service *s, uint32_t client, char what, enum phone_result r)
{
	char line[40];

	if (r != PHONE_OK || what == 'O') {
		snprintf(line, sizeof(line), "F %c %s", what, name_of(r));
		s->host.line(s->host.arg, client, line);
	}
}

static void
for_calls(struct phone_service *s, uint32_t client, char what, char *const p[3])
{
	uint32_t v = 0;
	enum phone_result r = PHONE_BAD;

	if (what == 'D' && p[0] != NULL) {
		uint8_t id = 0;
		char line[40];

		r = s->modem->dial(s->b, p[0], &id, s->now);
		if (r == PHONE_EMERGENCY) {
			s->host.notice(s->host.arg, PHONE_SAY_NO_EMERGENCY, 0);
		}
		snprintf(line, sizeof(line), "F D %s %u", name_of(r), r == PHONE_OK ? id : 0);
		s->host.line(s->host.arg, client, line);
		return;
	}
	if (number(p[0], 255, &v)) {
		switch (what) {
		case 'A': r = s->modem->answer(s->b, (uint8_t)v, s->now); break;
		case 'E': r = s->modem->hang_up(s->b, (uint8_t)v, s->now); break;
		case 'T': r = p[1] != NULL && strlen(p[1]) == 1 ? s->modem->tone(s->b, (uint8_t)v, p[1][0], s->now) : PHONE_BAD; break;
		case 'U': r = v <= 1 ? s->modem->mute(s->b, v == 1, s->now) : PHONE_BAD; break;
		default: break;
		}
	}
	answer_to(s, client, what, r);
}

void
phone_service_line(struct phone_service *s, uint32_t client, const char *line, uint64_t now)
{
	char *p[3] = { NULL, NULL, NULL }, *rest, *copy = s->out;
	uint32_t v;

	s->now = now;
	if (strlen(line) < 3 || strlen(line) >= sizeof(s->out) || line[1] != ' ') {
		return;
	}
	strcpy(copy, line);
	rest = copy + 2;
	for (uint32_t i = 0; i < 3 && rest != NULL; i++) {
		p[i] = rest;
		if ((rest = strchr(rest, ' ')) != NULL) {
			*rest++ = 0;
		}
	}
	if (rest != NULL) {
		return;
	}
	if (line[0] == 'H') {
		hello(s, client, p[0]);
	} else if (s->is[client] == PHONE_FOR_CALLS && strchr("DAETU", line[0]) != NULL) {
		for_calls(s, client, line[0], p);
	} else if (s->is[client] == PHONE_FOR_TEXTS && line[0] == 'X' && p[2] != NULL && number(p[0], UINT32_MAX, &v)) {
		phones_text_to_send(s, client, v, p[1], p[2]);
	} else if (s->is[client] == PHONE_FOR_TEXTS && line[0] == 'K' && number(p[0], UINT32_MAX, &v)) {
		phones_text_taken(s, v);
	} else if (s->is[client] == PHONE_FOR_TOOL && line[0] == 'O' && number(p[0], 1, &v)) {
		answer_to(s, client, 'O', s->modem->radio(s->b, v == 1, now));
	} else if (s->is[client] == PHONE_FOR_TOOL && line[0] == 'P') {
		enum phone_result r = phone_service_pin(s, p[0], now);

		if (r == PHONE_OK) {
			s->pin_from = (uint8_t)(client + 1);
		} else {
			answer_to(s, client, 'P', r);
		}
	}
	memset(copy, 0, strlen(line));                  /* (a PIN, a number or a text) */
}

enum phone_result
phone_service_pin(struct phone_service *s, const char *digits, uint64_t now)
{
	s->now = now;
	return s->modem->pin(s->b, digits, now);
}

void
phone_service_tick(struct phone_service *s, uint64_t now, int64_t wall)
{
	const struct phone_call *c;
	bool talks = false;

	s->now = now;
	s->wall = wall;
	/*
	 * A call goes on and the program that shows it is gone (it crashed: launchd starts it again within seconds): nobody sees the
	 * call, nobody can end it, and it hears. One that only rings is left to ring.
	 */
	for (unsigned i = 0; (c = s->modem->call(s->b, i)) != NULL; i++) {
		talks = talks || (c->state != PHONE_CALL_INCOMING && c->state != PHONE_CALL_WAITING);
	}
	if (!talks || phones_anybody(s, PHONE_FOR_CALLS)) {
		s->alone = 0;
	} else if (s->alone == 0) {
		s->alone = now;
	} else if (now - s->alone >= ALONE_MS) {
		phones_say(s, "a call, and no program that shows it for %u s: ended", ALONE_MS / 1000);
		for (unsigned i = 0; (c = s->modem->call(s->b, i)) != NULL; i++) {
			(void)s->modem->hang_up(s->b, c->id, now);
		}
		s->alone = now;
	}
	phones_texts_tick(s);
}
