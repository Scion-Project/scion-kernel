/* SPDX-License-Identifier: MIT-0 */
/* session.c: session.h says what this is. */
#include "session.h"
#include "le.h"

#include <stdio.h>
#include <string.h>

const char *
kepler_state_name(enum kepler_state s)
{
	static const char *const names[] = { "off", "linking", "finding the service", "opening it", "ready", "failed" };

	return s <= KEPLER_FAILED ? names[s] : "?";
}

static void
fail(struct kepler *k, const char *why)
{
	k->state = KEPLER_FAILED;
	k->ops->log(k->ctx, why);
}

static uint64_t now_ms(struct kepler *k) { return k->ops->now_ns(k->ctx) / 1000000; }

/* ---- to the chip -------------------------------------------------------------------------------------------------- */

/* the question that goes with the state: who is there, or may the service be opened */
static void
ask(struct kepler *k)
{
	uint8_t b[CHPP_APP_HEADER];
	struct chpp_app a = {
		k->state == KEPLER_OPENING ? k->handle : CHPP_DISCOVERY, CHPP_CLIENT_REQUEST, ++k->transaction, 0,
		k->state == KEPLER_OPENING ? BETP_OPEN : 0,
	};

	k->asks++;
	k->asked_ms = now_ms(k);
	(void)chpp_send(&k->chpp, b, chpp_app_write(b, &a));    /* not taken: asked again when the answer does not come */
}

static void
go_on(struct kepler *k, enum kepler_state s)
{
	k->state = s;
	k->asks = 0;
	ask(k);
}

static bool
say_osp(struct kepler *k, uint8_t sid, const uint8_t *b, size_t n)
{
	uint8_t d[CHPP_TX_MAX];
	struct betp_msg m = { OSP_AIDING, sid, OSP_PROTOCOL, b, n };

	return chpp_send(&k->chpp, d, betp_write(d, sizeof(d), k->handle, &m));
}

/* what the chip is told follows what is wanted */
static void
settle(struct kepler *k)
{
	uint8_t qos[OSP_REQUEST_MAX], pos[OSP_REQUEST_MAX];
	bool ok;

	if (k->state != KEPLER_READY || k->wanted == k->asked_for || k->chpp.count + 2 > CHPP_QUEUE) return;
	if (k->wanted) {
		ok = say_osp(k, OSP_QOS_REQ, qos, osp_qos_req(qos, false)) &&
		    say_osp(k, OSP_POS_REQ, pos, osp_pos_req(pos, KEPLER_PERIOD_MS));
	} else {
		ok = say_osp(k, OSP_POS_REQ, pos, osp_pos_req(pos, 0)) &&
		    say_osp(k, OSP_QOS_REQ, qos, osp_qos_req(qos, true));
	}
	if (ok) k->asked_for = k->wanted;
}

void
kepler_search(struct kepler *k, bool on)
{
	if (on && !k->wanted) memset(&k->n, 0, sizeof(k->n));
	k->wanted = on;
	settle(k);
}

/* ---- from the chip ------------------------------------------------------------------------------------------------ */

static void
take_nav(struct kepler *k, const struct betp_msg *m)
{
	struct gw_fix f;

	k->n.nav++;
	switch (osp_nav_fix(m->b, m->n, k->ops->now_ns(k->ctx), &f, &k->n.used)) {
	case OSP_FIX:
		k->n.fixes++;
		if (k->wanted) k->ops->fix(k->ctx, &f);
		break;
	case OSP_NO_FIX: break;
	case OSP_NOT_MEASURED: k->n.not_measured++; break;
	case OSP_NONSENSE: k->n.nonsense++; break;
	}
}

static void
take_sats(struct kepler *k, const struct betp_msg *m)
{
	struct osp_sats s;

	if (!osp_nav_sats(m->b, m->n, &s)) { k->n.nonsense++; return; }
	k->n.coming = s.first ? s.listed : k->n.coming + s.listed;
	k->n.in_view = k->n.coming;
	if (s.best_cn0 > k->n.best_cn0) k->n.best_cn0 = s.best_cn0;
}

static void
take_message(void *ctx, const struct betp_msg *m)
{
	struct kepler *k = ctx;

	if (m->mid != OSP_NAV || m->protocol != OSP_PROTOCOL) return;
	if (m->sid == OSP_NAV_DATA) take_nav(k, m);
	else if (m->sid == OSP_NAV_SATS) take_sats(k, m);
}

/* the answer to ask(); anything late or for another question is not one */
static void
take_answer(struct kepler *k, const struct chpp_app *a, const uint8_t *b, size_t n)
{
	if (a->transaction != k->transaction) return;
	if (k->state == KEPLER_FINDING && a->handle == CHPP_DISCOVERY && a->command == 0) {
		k->handle = a->error == 0 ? betp_handle(b, n) : 0;
		if (k->handle == 0) fail(k, "the chip answers, but does not offer its positioning service");
		else go_on(k, KEPLER_OPENING);
	} else if (k->state == KEPLER_OPENING && a->handle == k->handle && a->command == BETP_OPEN) {
		if (a->error != 0) { fail(k, "the chip refuses to open its positioning service"); return; }
		k->state = KEPLER_READY;
		k->ops->log(k->ctx, "the chip's positioning service is open");
		settle(k);
	}
}

/* the chip may ask too. This side offers nothing: an empty list to a discovery, a plain no to everything else */
static void
answer_chip(struct kepler *k, struct chpp_app a)
{
	uint8_t b[CHPP_APP_HEADER];

	a.type = CHPP_SERVICE_RESPONSE;
	a.error = a.handle == CHPP_DISCOVERY && a.command == 0 ? 0 : CHPP_UNSUPPORTED;
	(void)chpp_send(&k->chpp, b, chpp_app_write(b, &a));
}

static void
on_datagram(void *ctx, const uint8_t *b, size_t n)
{
	struct kepler *k = ctx;
	struct chpp_app a;

	if (!chpp_app_read(b, n, &a)) return;
	b += CHPP_APP_HEADER;
	n -= CHPP_APP_HEADER;
	if (a.type == CHPP_CLIENT_REQUEST) {
		answer_chip(k, a);
	} else if (a.type == CHPP_SERVICE_RESPONSE) {
		take_answer(k, &a, b, n);
	} else if (a.type == CHPP_SERVICE_NOTICE && a.command == BETP_FROM_CHIP && k->state == KEPLER_READY && a.handle == k->handle) {
		if (betp_read(b, n, take_message, k) < 0) k->n.broken++;
		else k->n.messages++;
	}
}

static void
on_up(void *ctx)
{
	struct kepler *k = ctx;

	if (k->state != KEPLER_LINKING) k->ops->log(k->ctx, "the chip started over");
	k->handle = 0;
	k->asked_for = false;
	go_on(k, KEPLER_FINDING);
}

static void on_wire(void *ctx, const uint8_t *b, size_t n) { struct kepler *k = ctx; k->ops->wire(k->ctx, b, n); }
static uint64_t on_now(void *ctx) { return now_ms(ctx); }

/* ---- the owner's side --------------------------------------------------------------------------------------------- */

void
kepler_begin(struct kepler *k, const struct kepler_ops *ops, void *ctx)
{
	static const struct chpp_ops chpp_ops = { on_wire, on_datagram, on_up, on_now };

	memset(k, 0, sizeof(*k));
	k->ops = ops;
	k->ctx = ctx;
	k->state = KEPLER_LINKING;
	chpp_init(&k->chpp, &chpp_ops, k);
	chpp_begin(&k->chpp);
}

void
kepler_bytes(struct kepler *k, const uint8_t *b, size_t n)
{
	if (k->state != KEPLER_OFF) chpp_bytes(&k->chpp, b, n);
}

void
kepler_tick(struct kepler *k)
{
	if (k->state == KEPLER_OFF || k->state == KEPLER_FAILED) return;
	chpp_tick(&k->chpp);
	if (k->chpp.state == CHPP_DEAD) { fail(k, "the chip does not answer"); return; }
	if ((k->state == KEPLER_FINDING || k->state == KEPLER_OPENING) && k->chpp.state == CHPP_UP &&
	    now_ms(k) - k->asked_ms >= KEPLER_ASK_MS) {
		if (k->asks < KEPLER_ASKS) ask(k);
		else fail(k, "the chip took the question and gave no answer");
	}
	settle(k);
}
