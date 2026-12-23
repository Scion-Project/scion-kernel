// SPDX-License-Identifier: MIT-0
/*
 * The telephony conversation (hakios.s5400_ril.h), the GPS chip's hand-over (hakios.s5400_gnss.h) and when the link is up
 * (hakios.s5400_wake.h), the modem's side played here from the layouts those headers' heads and docs/pixel10-modem.md give.
 * Networks, names and addresses are the ones kept for examples. Part of tools/modem/s5400-codec-test.sh.
 */
#include "check.h"
#include "hakios.s5400_ril.h"
#include "hakios.s5400_gnss.h"
#include "hakios.s5400_wake.h"

static struct s5400_ril r;
static uint8_t q[S5400_RIL_MOST];
static uint64_t now = 1000;

/* what is asked next: its number, 0 for nothing */
static uint32_t
next(void)
{
	uint32_t n = s5400_ril_say(&r, now, q);

	if (n == 0) {
		return 0;
	}
	CHECK(q[0] == 0 && q[1] == 0 && (uint32_t)(q[4] | q[5] << 8) == n && q[10] == 0 && q[11] == 0, "a question's head");
	CHECK(s5400_ril_say(&r, now, (uint8_t[S5400_RIL_MOST]){ 0 }) == 0, "one question at a time");
	return (uint32_t)(q[2] | q[3] << 8);
}

static bool
hear(uint8_t kind, uint32_t what, uint8_t error, const void *more, uint32_t n)
{
	uint32_t from = kind == 1 ? 12 : 8;
	uint8_t *m = calloc(1, from + n);
	bool known;

	m[0] = kind;
	m[2] = (uint8_t)what;
	m[3] = (uint8_t)(what >> 8);
	m[4] = (uint8_t)(from + n);
	m[5] = (uint8_t)((from + n) >> 8);
	if (kind == 1) {
		memcpy(m + 6, q + 6, 4);
		m[10] = error;
	}
	if (n != 0) {
		memcpy(m + from, more, n);
	}
	known = s5400_ril_heard(&r, m, from + n, now);
	free(m);
	return known;
}

static bool
answer(const void *more, uint32_t n)
{
	return hear(1, (uint32_t)(q[2] | q[3] << 8), 0, more, n);
}

static uint8_t item[0x84];

static void
make_item(uint8_t state)
{
	static const uint8_t ip[4] = { 192, 0, 2, 7 }, dns[4] = { 198, 51, 100, 1 };

	memset(item, 0, sizeof(item));
	item[2] = 1;
	item[3] = state;
	item[4] = 1;
	memcpy(item + 5, ip, 4);
	memcpy(item + 26, dns, 4);
	put32(item + 127, 1400);
}

/* a start as far as the first packet: every question in its order */
static void
start(bool radio)
{
	uint8_t version[70] = { 0xff, 'g', '5', '4', '0', '0', '-', 'x' }, card[15 - 12 + 63] = { 1, 0, 1, 2, 5 };
	uint8_t packet[20] = { 1, 0, 4, 14 }, oper[102] = "00101#", signal[2 + 4 * 29] = { 4, 0 };

	r = (struct s5400_ril){ .may_radio = radio, .apn = "internet.example" };
	CHECK(next() == 0, "nothing before the modem is ready");
	CHECK(hear(2, RIL_READY, 0, "\0\0", 2) && r.ready, "ready");
	CHECK(next() == RIL_VERSION && q[12] == 0xff && q[4] == 13 && answer(version, sizeof(version)) && strcmp(r.version, "g5400-x") == 0, "its version");
	if (!radio) {
		CHECK(next() == 0, "the radio is not switched on unless that is allowed");
		return;
	}
	CHECK(next() == RIL_RADIO && q[12] == 2 && q[13] == 0 && q[16] == 0 && q[17] == 0 && q[4] == 18 && answer(NULL, 0), "the radio on, for no emergency");
	CHECK(next() == 0 && hear(2, RIL_RADIO_CHANGED, 0, "\2\0\0\0", 4) && r.radio, "and it is");
	CHECK(next() == RIL_SIM && answer(card, sizeof(card)) && r.sim == S5400_SIM_READY, "the card");
	CHECK(next() == RIL_ALLOW && q[12] == 1 && answer(NULL, 0), "data allowed");
	CHECK(next() == RIL_ATTACH && q[4] == 0xfb && q[13] == 14 && strcmp((char *)q + 16, "internet.example") == 0 && q[218] == 1 && answer(NULL, 0), "the first attach's name");
	CHECK(next() == RIL_VOICE && answer(packet, 20), "the voice side");
	CHECK(next() == RIL_PACKET && answer(packet, 20) && r.registered == 1 && r.tech == 14, "the packet side: at home, LTE");
	CHECK(next() == RIL_OPERATOR && answer(oper, sizeof(oper)) && strcmp(r.oper, "00101") == 0, "the network's code");
	put32(signal + 2 + 4 * 16, 95);
	CHECK(next() == RIL_SIGNAL && answer(signal, sizeof(signal)) && r.dbm == -95, "how strong it is");
	make_item(1);
	CHECK(next() == RIL_CONTEXT && q[4] == 0xf6 && q[12] == 1 && q[13] == 14 && q[14] == 0 && q[15] == 2 && q[245] == 0 && answer(item, sizeof(item)) &&
	    r.context && memcmp(r.ip4, "\300\0\2\7", 4) == 0 && r.dns4[0][0] == 198 && r.mtu == 1400, "a data context, its addresses");
	CHECK(next() == 0, "and nothing more to ask");
}

static void
changes(void)
{
	uint8_t packet[20] = { 5, 0, 4, 21 }, two[1 + 2 * 0x84] = { 2 };
	uint32_t asked;

	start(true);
	/* the list of contexts: ours gone, ours back beside another's */
	CHECK(hear(2, RIL_CONTEXTS, 0, two, 1) == true && !r.context && r.ip4[0] == 192, "a list of nothing: ours has ended");
	CHECK(next() == RIL_CONTEXT, "asked for again");
	make_item(0);
	CHECK(answer(item, sizeof(item)) && !r.context && r.ip4[0] == 0, "refused by the network");
	now += S5400_RIL_AGAIN_MS - 1;
	CHECK(next() == 0, "not at once again");
	now++;
	CHECK(next() == RIL_CONTEXT, "after a while");
	two[0] = 2;
	make_item(1);
	item[2] = 9;
	memcpy(two + 1, item, sizeof(item));
	item[2] = 1;
	item[8] = 9;
	memcpy(two + 1 + 0x84, item, sizeof(item));
	CHECK(hear(2, RIL_CONTEXTS, 0, two, sizeof(two)) && r.context && r.ip4[3] == 9, "ours among two");
	make_item(1);
	CHECK(answer(item, sizeof(item)), "(answered)");
	/* tries end */
	(void)hear(2, RIL_CONTEXTS, 0, "\0", 1);
	make_item(0);
	for (asked = 0; asked < 40; asked++, now += S5400_RIL_AGAIN_MS) {
		if (next() != RIL_CONTEXT) {
			break;
		}
		(void)answer(item, sizeof(item));
	}
	CHECK(asked == S5400_RIL_TRIES, "not for ever");
	/* abroad: registered, and no context asked for */
	CHECK(hear(2, RIL_NETWORK_CHANGED, 0, NULL, 0) && next() == RIL_VOICE && answer(packet, 20) && next() == RIL_PACKET && answer(packet, 20) &&
	    r.registered == 5 && r.tech == 21 && next() == RIL_OPERATOR && hear(1, RIL_OPERATOR, 1, NULL, 0), "roaming");
	now += 100000;
	CHECK(next() == 0, "no data asked for abroad");
	packet[0] = 12;
	CHECK(hear(2, RIL_NETWORK_CHANGED, 0, NULL, 0) && next() == RIL_VOICE && answer(packet, 20) && next() == RIL_PACKET && answer(packet, 20) &&
	    r.registered == 2 && r.tech == 0, "searching, though it says emergency calls are possible");
	/* an answer that is not the one asked for, one that never comes */
	CHECK(next() == RIL_OPERATOR && !hear(1, RIL_SIM, 0, NULL, 0) && r.waiting == RIL_OPERATOR, "another question's answer");
	q[6] ^= 1;
	CHECK(!hear(1, RIL_OPERATOR, 0, NULL, 0) && r.waiting == RIL_OPERATOR, "another token");
	(void)hear(2, RIL_SIM_CHANGED, 0, NULL, 0);
	CHECK(next() == 0, "still waiting");
	now += S5400_RIL_ANSWER_MS;
	CHECK(next() == RIL_SIM && r.silent == 1, "given up, the next one asked");
	CHECK(hear(1, RIL_SIM, 11, NULL, 0) && r.sim == S5400_SIM_NONE && r.refused >= 1, "no card");
	/* a text comes: counted, and nothing is sent for it */
	CHECK(hear(2, RIL_SMS_CAME, 0, "\1\2\3\4", 4) && r.texts == 1 && next() == 0, "a text is not acknowledged");
	CHECK(hear(2, RIL_RADIO_CHANGED, 0, "\0\0\0\0", 4) && !r.radio && r.registered == 0, "the radio went off");
	CHECK(hear(2, RIL_RESTART, 0, NULL, 0) && !r.ready && r.may_radio && r.apn[0] == 'i' && r.version[0] == 0, "it starts anew: what was allowed stays");
}

static void
locked(void)
{
	uint8_t card[3 + 63] = { 1, 0, 1, 2, 2 };
	uint8_t sent = 0;

	start(true);
	r.sim = S5400_SIM_UNKNOWN;
	(void)hear(2, RIL_SIM_CHANGED, 0, NULL, 0);
	CHECK(next() == RIL_SIM && answer(card, sizeof(card)) && r.sim == S5400_SIM_LOCKED, "a card that wants its PIN");
	for (int i = 0; i < 10; i++, now += 60000) {
		sent |= next() != 0;
		r.waiting = 0;
	}
	CHECK(!sent, "no PIN is ever sent, and nothing else is asked of it");
}

/* anything at all from the modem, under the sanitizers; nothing but the questions above ever goes out */
static void
hostile(void)
{
	static const uint16_t known[] = { 0x010c, 0x0200, 0x0210, 0x0600, 0x0603, 0x0604, 0x0700, 0x0701, 0x0702, 0x070e, 0x0710, 0x0800, 0x0802, 0x0803,
		0x0804, 0x0805, 0x0900, 0x0901, 0x0906 };
	bool right = true;

	start(true);
	for (uint32_t i = 0; i < 300000; i++) {
		uint32_t n = rnd() % (rnd() % 8 == 0 ? 600 : 40);
		uint8_t *m = malloc(n + 1);

		for (uint32_t k = 0; k < n; k++) {
			m[k] = (uint8_t)(rnd() % 3 == 0 ? rnd() : rnd() % 4);
		}
		if (n >= 12) {
			uint16_t what = r.waiting != 0 && rnd() % 2 ? r.waiting : known[rnd() % (sizeof(known) / 2)];

			m[0] = rnd() % 8 == 0 ? (uint8_t)rnd() : (uint8_t)(1 + rnd() % 2);
			m[2] = (uint8_t)what;
			m[3] = (uint8_t)(what >> 8);
			m[4] = (uint8_t)n;
			m[5] = (uint8_t)(n >> 8);
			if (m[0] == 1) {
				put32(m + 6, r.token);
			}
		}
		(void)s5400_ril_heard(&r, m, n, now);
		free(m);
		now += rnd() % 5000;
		if (s5400_ril_say(&r, now, q) != 0) {
			uint32_t what = (uint32_t)(q[2] | q[3] << 8);

			right = right && (what == RIL_SIM || what == RIL_CONTEXT || what == RIL_ATTACH || what == RIL_VOICE || what == RIL_PACKET ||
			    what == RIL_OPERATOR || what == RIL_ALLOW || what == RIL_RADIO || what == RIL_SIGNAL || what == RIL_VERSION);
		}
		right = right && memchr(r.version, 0, sizeof(r.version)) != NULL && memchr(r.oper, 0, sizeof(r.oper)) != NULL;
	}
	CHECK(right, "whatever it says: only the questions this knows, and texts with an end");
}

/* the modem's half of the GPS chip's hand-over; each answer kind, 0, status and, for some, a value */
static void
gnss(void)
{
	static const struct {
		uint8_t say[14], length;
		uint8_t back[7], back_length;
	} cold[] = {
		{ { 1, 2 }, 2, { 1, 0, 0, 0 }, 7 },
		{ { 9, 14, 0, 0, 5, 0, 4, 0x30, 4, 0x40 }, 14, { 9 }, 7 },
		{ { 2, 2 }, 2, { 2 }, 3 },
		{ { 3, 2 }, 2, { 3 }, 3 },
		{ { 4, 2 }, 2, { 4 }, 3 },
		{ { 5, 14, 0, 0, 0, 0, 0, 0, 0, 0, 0xe8, 0x9a, 0x10, 0 }, 14, { 5 }, 3 },
		{ { 9, 14, 0x20, 0, 2, 0, 1, 0, 0, 0x60 }, 14, { 9 }, 7 },
	};
	struct s5400_gnss g = { .image = 0x109ae8 };
	uint8_t out[S5400_GNSS_MESSAGE];
	const char *why;

	for (uint32_t i = 0; i < 7; i++) {
		CHECK(s5400_gnss_say(&g, out) == cold[i].length && memcmp(out, cold[i].say, cold[i].length) == 0, "the next question, byte for byte");
		CHECK(s5400_gnss_answer_length(&g) == cold[i].back_length, "how long its answer is");
		CHECK(s5400_gnss_heard(&g, cold[i].back, cold[i].back_length, &why) == S5400_GNSS_NEXT, "its answer");
	}
	CHECK(g.at == S5400_G_DONE && !g.ran && s5400_gnss_say(&g, out) == 0, "done");
	/* the modem is not ready yet: the first is asked again */
	g = (struct s5400_gnss){ .image = 1 };
	CHECK(s5400_gnss_heard(&g, (const uint8_t[7]){ 1, 0, 1 }, 7, &why) == S5400_GNSS_SAME && s5400_gnss_heard(&g, out, 0, &why) == S5400_GNSS_SAME, "again");
	/* started before: quieted, not powered; runs already: left alone */
	CHECK(s5400_gnss_heard(&g, (const uint8_t[7]){ 1, 0, 0, 2 }, 7, &why) == S5400_GNSS_NEXT && g.count == 2 &&
	    s5400_gnss_heard(&g, (const uint8_t[7]){ 9 }, 7, &why) == S5400_GNSS_NEXT && s5400_gnss_say(&g, out) == 14 && out[4] == 2 && out[5] == 1, "once more");
	g = (struct s5400_gnss){ .at = S5400_G_RUNS };
	CHECK(s5400_gnss_heard(&g, (const uint8_t[7]){ 9, 0, 0, 1, 0, 0, 0x60 }, 7, &why) == S5400_GNSS_NEXT && g.ran && g.at == S5400_G_DONE, "it runs already");
	g = (struct s5400_gnss){ .at = S5400_G_LOAD };
	CHECK(s5400_gnss_heard(&g, (const uint8_t[3]){ 5, 0, 1 }, 3, &why) == S5400_GNSS_FAILED && why != NULL, "not copied");
	CHECK(s5400_gnss_heard(&g, (const uint8_t[3]){ 6, 0, 0 }, 3, &why) == S5400_GNSS_FAILED && strstr(why, "crashed") != NULL, "it has crashed");
	g = (struct s5400_gnss){ .at = S5400_G_RUN };
	CHECK(s5400_gnss_heard(&g, (const uint8_t[7]){ 9, 0, 0, 3 }, 7, &why) == S5400_GNSS_FAILED, "not started");
	CHECK(s5400_gnss_heard(&g, (const uint8_t[3]){ 9, 0, 0 }, 3, &why) == S5400_GNSS_FAILED, "an answer cut short");
}

static void
wake(void)
{
	struct s5400_wake w = { .up = true };

	CHECK(s5400_wake_next(&w, 0, true, false) == S5400_STAY && s5400_wake_next(&w, 1000, true, false) == S5400_STAY, "its line holds the link");
	CHECK(s5400_wake_next(&w, 1000, false, true) == S5400_STAY && s5400_wake_next(&w, 2000, false, true) == S5400_STAY, "so does what waits for it");
	CHECK(s5400_wake_next(&w, 2000, false, false) == S5400_STAY && s5400_wake_next(&w, 2020, true, false) == S5400_STAY &&
	    s5400_wake_next(&w, 2040, false, false) == S5400_STAY && s5400_wake_next(&w, 2069, false, false) == S5400_STAY, "a short low does not count");
	CHECK(s5400_wake_next(&w, 2070, false, false) == S5400_LINK_DOWN && !w.up, "long enough: the link goes");
	CHECK(s5400_wake_next(&w, 9000, false, false) == S5400_STAY, "nobody wants it");
	CHECK(s5400_wake_next(&w, 9001, true, false) == S5400_LINK_UP && w.up, "the modem wants it");
	w = (struct s5400_wake){ 0 };
	CHECK(s5400_wake_next(&w, 100, false, true) == S5400_ASK && s5400_wake_next(&w, 101, false, true) == S5400_STAY, "asked, once");
	CHECK(s5400_wake_next(&w, 200, true, true) == S5400_LINK_UP && !w.asked, "and it answers");
	w = (struct s5400_wake){ 0 };
	(void)s5400_wake_next(&w, 100, false, true);
	CHECK(s5400_wake_next(&w, 5099, false, true) == S5400_STAY && s5400_wake_next(&w, 5100, false, true) == S5400_DEAF, "no answer: gone");
}

int
main(void)
{
	start(false);
	start(true);
	changes();
	locked();
	hostile();
	gnss();
	wake();
	return report("talk");
}
