/* SPDX-License-Identifier: MIT-0 */
/*
 * The rules of a USB-C port (drivers/usb/typec/core) and the standard port controller's registers
 * (drivers/usb/typec/tcpci) on a computer: tools/typec-port-test.sh, under the sanitizers. The port is looked at the way
 * a driver does it, at the times it asks for, while a cable is put in, turned, pulled, half pulled and shaken. The
 * numbers expected are the specification's, said here again and not taken from the headers.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.tcpci.h"
#include "hakios.typec_offer.h"
#include "hakios.typec_port.h"

static unsigned checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static const struct typec_timing timing = { .cc_debounce_ms = 170, .pd_debounce_ms = 20, .bare_vbus_ms = 500, .restless_ms = 1000,
	.power_lost_ms = 3000 };

#define NONE    ((struct typec_seen){ false, TYPEC_CC_OPEN, TYPEC_CC_OPEN })
#define SOURCE1(rp) ((struct typec_seen){ true, rp, TYPEC_CC_OPEN })
#define SOURCE2(rp) ((struct typec_seen){ true, TYPEC_CC_OPEN, rp })
#define DEF     TYPEC_CC_RP_DEFAULT
#define A15     TYPEC_CC_RP_1A5
#define A3      TYPEC_CC_RP_3A

static struct typec_port p;
static uint64_t now;
static uint32_t seen_events;

static void
fresh(void)
{
	typec_port_init(&p, &timing);
	now = 1000;
	seen_events = 0;
}

/* the lines so for ms: looked at every `every` ms. The events of that time */
static uint32_t
hold_every(struct typec_seen s, uint32_t ms, uint32_t every)
{
	uint32_t ev = 0;
	uint64_t end = now + ms;

	for (; now < end; now += every) {
		ev |= typec_port_look(&p, &s, now);
	}
	seen_events |= ev;
	return ev;
}

static uint32_t
hold(struct typec_seen s, uint32_t ms)
{
	return hold_every(s, ms, 5);
}

/* how long until the first event of `want`, looked at as the port asks to be; ~0u when it has not come after `most` */
static uint32_t
until(struct typec_seen s, uint32_t want, uint32_t most, uint32_t idle)
{
	uint64_t start = now;

	while (now - start <= most) {
		if (typec_port_look(&p, &s, now) & want) {
			return (uint32_t)(now - start);
		}
		now += typec_port_wait_ms(&p, idle);
	}
	return ~0u;
}

static void
in_and_out(void)
{
	uint32_t t;

	fresh();
	CHECK(typec_port_look(&p, &NONE, now) == 0 && p.state == TYPEC_UNATTACHED, "an empty port");
	CHECK(typec_port_link(&p, now) == TYPEC_LINK_SAY_NOTHING, "nothing said of a cable before the first one was seen");
	for (int side = 1; side <= 2; side++) {
		for (int rp = DEF; rp <= (int)A3; rp++) {
			struct typec_seen s = side == 1 ? SOURCE1(rp) : SOURCE2(rp);
			static const uint32_t ma[] = { 500, 1500, 3000 };

			CHECK(hold(s, 165) == 0 && p.state == TYPEC_ATTACH_WAIT, "not believed before 170 ms");
			CHECK(hold(s, 20) == TYPEC_EV_ATTACHED && p.state == TYPEC_ATTACHED, "attached after them");
			CHECK(p.plug.kind == TYPEC_KIND_SOURCE && p.plug.side == (side == 1 ? TYPEC_SIDE_CC1 : TYPEC_SIDE_CC2), "the side of the plug");
			CHECK(typec_current_ma(p.plug.rp) == ma[rp - DEF], "and the current offered");
			CHECK(typec_port_link(&p, now) == TYPEC_LINK_THERE, "the link is told");
			CHECK(hold(s, 60000) == 0, "and a minute of nothing new says nothing");
			CHECK(hold(NONE, 15) == 0 && typec_port_link(&p, now) == TYPEC_LINK_THERE, "15 ms without VBUS are a glitch");
			CHECK(hold(NONE, 15) == TYPEC_EV_DETACHED && p.state == TYPEC_UNATTACHED, "20 are the cable pulled");
			CHECK(typec_port_link(&p, now) == TYPEC_LINK_GONE && p.plug.kind == TYPEC_KIND_NONE, "and the link is told");
		}
	}
	CHECK(p.attaches == 6 && p.detaches == 6, "six in, six out");

	/* at the times the port asks for: seen soon, and with few looks */
	fresh();
	t = until(SOURCE1(A3), TYPEC_EV_ATTACHED, 5000, 500);
	CHECK(t >= 170 && t <= 215, "attached within a quarter of the debounce more");
	hold(SOURCE1(A3), 100);
	CHECK(typec_port_wait_ms(&p, 2000) == 2000, "nothing going on: as long as the caller likes");
	t = until(NONE, TYPEC_EV_DETACHED, 5000, 2000);
	CHECK(t >= 20 && t <= 40, "and the pull within two short looks");
	/* looked at rarely: still seen, only late */
	fresh();
	hold_every(SOURCE2(DEF), 1500, 500);
	CHECK(p.state == TYPEC_ATTACHED && p.plug.side == TYPEC_SIDE_CC2, "a slow poll sees it too");
	hold_every(NONE, 1500, 500);
	CHECK(p.state == TYPEC_UNATTACHED, "and its end");
}

static void
glitches(void)
{
	fresh();
	/* a plug scraping in: VBUS and the line come and go, then stay */
	for (int i = 0; i < 20; i++) {
		hold(SOURCE1(A15), 40);
		hold(NONE, 30);
	}
	CHECK(seen_events == 0 && p.attaches == 0, "contacts that bounce are not a plug");
	hold(SOURCE1(A15), 10);
	hold(NONE, 10);
	hold(SOURCE1(A15), 160);
	CHECK(p.attaches == 1, "a gap under 20 ms does not start the wait again");
	/* lines that change sides start the wait again */
	fresh();
	hold(SOURCE1(A15), 150);
	hold(SOURCE2(A15), 150);
	CHECK(p.attaches == 0, "another side: its time starts now");
	hold(SOURCE2(A15), 30);
	CHECK(p.attaches == 1 && p.plug.side == TYPEC_SIDE_CC2, "and it is that side");
	/* the current settling while waiting is not another plug */
	fresh();
	hold(SOURCE1(DEF), 100);
	hold(SOURCE1(A3), 80);
	CHECK(p.attaches == 1 && p.plug.rp == A3, "the current of the moment it attached");
	/* a bad contact that never settles, with VBUS there: the console must come up anyway */
	fresh();
	for (int i = 0; i < 12; i++) {
		hold(SOURCE1(A15), 50);
		hold((struct typec_seen){ true, TYPEC_CC_OPEN, TYPEC_CC_OPEN }, 50);
	}
	CHECK(p.attaches == 1, "taken as it is after a second");
	/* and it does not go again for the same flutter */
	seen_events = 0;
	for (int i = 0; i < 50; i++) {
		hold(SOURCE1(A15), 50);
		hold((struct typec_seen){ true, TYPEC_CC_OPEN, TYPEC_CC_OPEN }, 120);
	}
	CHECK(!(seen_events & TYPEC_EV_DETACHED), "nor taken out for it");
	CHECK(typec_port_wait_ms(&p, 500) == 20, "looked at closely while it flutters");
}

static void
replug(void)
{
	/* the same way round, VBUS seen to go */
	fresh();
	hold(SOURCE1(A3), 300);
	CHECK(hold(NONE, 30) == TYPEC_EV_DETACHED, "pulled");
	CHECK(hold(SOURCE1(A3), 185) == TYPEC_EV_ATTACHED && p.attaches == 2 && p.detaches == 1, "and back 30 ms later");
	/* so fast that only the line was seen to go: VBUS is held up by the phone's capacitors */
	CHECK(hold((struct typec_seen){ true, TYPEC_CC_OPEN, TYPEC_CC_OPEN }, 165) == 0, "a line open for 165 ms with VBUS there");
	CHECK(hold((struct typec_seen){ true, TYPEC_CC_OPEN, TYPEC_CC_OPEN }, 10) == TYPEC_EV_DETACHED, "is a pull at 170");
	CHECK(typec_port_link(&p, now) == TYPEC_LINK_GONE, "the link told");
	hold(SOURCE1(A3), 185);
	CHECK(p.attaches == 3, "and in again");
	/* turned round between two looks: nobody saw it out */
	seen_events = 0;
	CHECK(typec_port_look(&p, &SOURCE2(A3), now) == TYPEC_EV_DETACHED && typec_port_link(&p, now) == TYPEC_LINK_GONE, "the other side: it was out");
	CHECK(hold(SOURCE2(A3), 185) == TYPEC_EV_ATTACHED && p.plug.side == TYPEC_SIDE_CC2, "and in, turned round");
	/* a hundred times, at random-looking times, looked at as asked: never lost count, never stuck */
	for (int i = 0; i < 100; i++) {
		uint32_t before = p.attaches;
		CHECK(until(NONE, TYPEC_EV_DETACHED, 3000, 250) != ~0u, "each pull seen");
		now += (uint32_t)(i * 37 % 211);
		CHECK(until(i & 1 ? SOURCE1(DEF) : SOURCE2(A15), TYPEC_EV_ATTACHED, 3000, 500) != ~0u && p.attaches == before + 1, "each plug seen");
		CHECK(p.plug.side == (i & 1 ? TYPEC_SIDE_CC1 : TYPEC_SIDE_CC2), "the right way round");
	}
}

static void
current(void)
{
	fresh();
	hold(SOURCE1(A3), 300);
	CHECK(hold(SOURCE1(DEF), 5) == TYPEC_EV_CURRENT && p.plug.rp == DEF, "less offered: believed at once");
	CHECK(hold(SOURCE1(A15), 20) == 0 && p.plug.rp == DEF, "more: not before 20 ms");
	CHECK(typec_port_wait_ms(&p, 500) == 20, "looked at again soon");
	CHECK(hold(SOURCE1(A15), 5) == TYPEC_EV_CURRENT && p.plug.rp == A15, "then");
	hold(SOURCE1(DEF), 5);
	CHECK(hold(SOURCE1(A15), 15) == 0 && hold(SOURCE1(A3), 15) == 0 && hold(SOURCE1(DEF), 5) == 0 && p.plug.rp == DEF,
	    "two short rises are none");
	CHECK(p.attaches == 1 && p.detaches == 0, "and none of it a pull");
}

static void
power(void)
{
	struct typec_seen dead = { false, A15, TYPEC_CC_OPEN };

	/* a source that restarts its power (a USB-PD hard reset): the cable stays in */
	fresh();
	hold(SOURCE1(A15), 300);
	CHECK(hold(dead, 30) == TYPEC_EV_POWER_LOST && p.state == TYPEC_POWER_LOST, "the source there, its VBUS not");
	CHECK(typec_port_link(&p, now) == TYPEC_LINK_GONE, "the link down meanwhile");
	CHECK(hold(dead, 800) == 0 && typec_is_attached(&p), "still plugged in");
	CHECK(hold(SOURCE1(A15), 5) == TYPEC_EV_POWER_BACK && p.state == TYPEC_ATTACHED && p.restarts == 1, "and back at once");
	CHECK(typec_port_link(&p, now) == TYPEC_LINK_THERE && p.detaches == 0, "without having been out");
	/* never back: said once, and the link left to itself */
	hold(dead, 30);
	CHECK(hold(dead, 2900) == 0 && typec_port_link(&p, now) == TYPEC_LINK_GONE, "three seconds waited");
	CHECK(hold(dead, 200) == TYPEC_EV_NO_POWER && hold(dead, 10000) == 0, "then said, once");
	CHECK(typec_port_link(&p, now) == TYPEC_LINK_SAY_NOTHING, "the link told nothing: the reading may be wrong");
	CHECK(hold(NONE, 30) == TYPEC_EV_DETACHED, "and out");
	/* a source with no VBUS from the start */
	fresh();
	CHECK(hold(dead, 2900) == 0 && p.state == TYPEC_ATTACH_WAIT, "a source and no VBUS is not attached");
	CHECK(hold(dead, 200) == TYPEC_EV_NO_POWER && hold(dead, 10000) == 0, "said once, after three seconds");
	CHECK(typec_port_wait_ms(&p, 500) == 500, "and no longer watched closely");
	CHECK(hold(SOURCE1(A15), 200) == TYPEC_EV_ATTACHED, "until its VBUS comes");
	/* VBUS from a cable without the pull-up */
	fresh();
	CHECK(hold((struct typec_seen){ true, TYPEC_CC_OPEN, TYPEC_CC_OPEN }, 495) == 0, "VBUS alone: half a second");
	CHECK(hold((struct typec_seen){ true, TYPEC_CC_OPEN, TYPEC_CC_OPEN }, 10) == TYPEC_EV_ATTACHED && p.plug.kind == TYPEC_KIND_BARE &&
	    p.plug.side == TYPEC_SIDE_UNKNOWN && typec_current_ma(p.plug.rp) == 500, "then it is in, side unknown, 500 mA");
	CHECK(hold((struct typec_seen){ true, TYPEC_CC_OPEN, TYPEC_CC_OPEN }, 5000) == 0, "and stays in with no line to look at");
	hold(SOURCE2(A15), 30);
	CHECK(p.plug.kind == TYPEC_KIND_SOURCE && p.plug.side == TYPEC_SIDE_CC2 && p.plug.rp == A15 && p.attaches == 1, "a line that shows late");
	CHECK(hold(NONE, 30) == TYPEC_EV_DETACHED, "and out");
}

static void
partners(void)
{
	struct typec_seen stick = { false, TYPEC_CC_RD, TYPEC_CC_OPEN }, active = { false, TYPEC_CC_RA, TYPEC_CC_RD };
	struct typec_plug d;

	fresh();
	CHECK(hold(stick, 1000) == TYPEC_EV_PARTNER_SINK && p.state == TYPEC_PARTNER_SINK && p.attaches == 0, "a stick: seen, said once");
	hold(NONE, 100);
	CHECK(p.state == TYPEC_UNATTACHED, "gone again");
	CHECK(hold(active, 100) == TYPEC_EV_PARTNER_SINK, "through a cable with electronics too");
	CHECK(typec_port_link(&p, now) == TYPEC_LINK_SAY_NOTHING, "it is no computer");
	fresh();
	hold(SOURCE1(A15), 300);
	hold(NONE, 30);
	hold(stick, 100);
	CHECK(typec_port_link(&p, now) == TYPEC_LINK_GONE, "nor is it the cable coming back");
	CHECK(hold((struct typec_seen){ false, TYPEC_CC_RA, TYPEC_CC_OPEN }, 1000) == 0 && p.state == TYPEC_UNATTACHED, "a bare cable is nothing");

	/* the debug accessory's pairs (specification, table B-2), both ways round */
	static const struct { enum typec_cc high, low, is; } pair[] = { { A3, A15, DEF }, { A15, DEF, A15 }, { A3, DEF, A3 } };
	for (unsigned i = 0; i < 3; i++) {
		d = typec_plug_of(&(struct typec_seen){ true, pair[i].high, pair[i].low });
		CHECK(d.kind == TYPEC_KIND_DEBUG && d.side == TYPEC_SIDE_CC1 && d.rp == pair[i].is, "a debug accessory's current");
		d = typec_plug_of(&(struct typec_seen){ true, pair[i].low, pair[i].high });
		CHECK(d.kind == TYPEC_KIND_DEBUG && d.side == TYPEC_SIDE_CC2 && d.rp == pair[i].is, "and the other way round");
	}
	d = typec_plug_of(&(struct typec_seen){ true, DEF, DEF });
	CHECK(d.kind == TYPEC_KIND_DEBUG && d.side == TYPEC_SIDE_UNKNOWN && d.rp == DEF, "two alike say no side");
	fresh();
	hold((struct typec_seen){ true, A3, DEF }, 300);
	CHECK(p.state == TYPEC_ATTACHED && typec_port_link(&p, now) == TYPEC_LINK_THERE, "it carries a computer like any other");
}

static void
offers(void)
{
	struct typec_plug plug = { TYPEC_KIND_SOURCE, TYPEC_SIDE_CC1, DEF };
	struct typec_offer o;
	static const struct { enum typec_cc rp; enum typec_bc12 bc; bool host; int type, ma; } want[] = {
		{ DEF, TYPEC_BC12_NOT_KNOWN, false, 0, 500 }, { A15, TYPEC_BC12_NOT_KNOWN, false, 5, 1500 }, { A3, TYPEC_BC12_NOT_KNOWN, false, 5, 3000 },
		{ DEF, TYPEC_BC12_SDP, false, 1, 500 }, { A15, TYPEC_BC12_SDP, false, 1, 1500 }, { DEF, TYPEC_BC12_CDP, false, 3, 1500 },
		{ DEF, TYPEC_BC12_DCP, false, 2, 1500 }, { A3, TYPEC_BC12_DCP, false, 2, 3000 }, { DEF, TYPEC_BC12_NOT_KNOWN, true, 1, 500 },
		{ A3, TYPEC_BC12_NOT_KNOWN, true, 1, 3000 }, { DEF, TYPEC_BC12_DCP, true, 1, 1500 }, { DEF, TYPEC_BC12_CDP, true, 3, 1500 },
	};
	for (unsigned i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
		plug.rp = want[i].rp;
		o = typec_offer_of(&plug, want[i].bc, want[i].host, 5050);
		CHECK(o.usb_type == want[i].type && o.ma == want[i].ma && o.mv == 5050, "what is on the port, and how much it offers");
	}
}

/* ---- the port controller's registers ---- */

static struct tcpci_look
look(uint8_t role, uint8_t cc, uint8_t power)
{
	return (struct tcpci_look){ .role_control = role, .cc_status = cc, .power_status = power };
}

static void
registers(void)
{
	uint8_t b[9] = { 0x01, 0x0a, 0x00, 0x60, 0x12, 0x0c, 0x80, 0x01, 0x02 };
	struct tcpci_look l = tcpci_look_of(b);
	struct typec_seen s;

	CHECK(l.tcpc_control == 1 && l.role_control == 0x0a && l.fault_control == 0 && l.power_control == 0x60 && l.cc_status == 0x12 &&
	    l.power_status == 0x0c && l.fault_status == 0x80 && l.extended_status == 1 && l.alert_extended == 2, "nine bytes, each in its place");
	CHECK(TCPCI_LOOK_FIRST == 0x19 && TCPCI_LOOK_BYTES == 9, "0x19 to 0x21");
	/* the chip shows Rd: CC1's state is bits 1:0, CC2's 3:2; 1 is 500 mA, 2 1.5 A, 3 3 A */
	for (unsigned c1 = 0; c1 < 4; c1++) {
		for (unsigned c2 = 0; c2 < 4; c2++) {
			static const enum typec_cc rp[] = { TYPEC_CC_OPEN, DEF, A15, A3 }, rd[] = { TYPEC_CC_OPEN, TYPEC_CC_RA, TYPEC_CC_RD, TYPEC_CC_OPEN };
			uint8_t cc = (uint8_t)(c2 << 2 | c1);

			l = look(0x0a, cc, 0x0c);
			s = tcpci_seen(&l, false);
			CHECK(s.cc1 == rp[c1] && s.cc2 == rp[c2] && s.vbus, "told to be a sink: a source's current");
			l = look(0x4a, cc | 0x10, 0x0c);
			s = tcpci_seen(&l, false);
			CHECK(s.cc1 == rp[c1] && s.cc2 == rp[c2], "found out by itself: the same");
			l = look(0x05, cc, 0x08);
			s = tcpci_seen(&l, true);
			CHECK(s.cc1 == rd[c1] && s.cc2 == rd[c2] && !s.vbus, "shown as a source: what pulls down");
			l = look(0x4f, cc, 0x08);
			s = tcpci_seen(&l, true);
			CHECK(s.cc1 == rd[c1] && s.cc2 == rd[c2], "by itself too");
			l = look(0x4a, cc, 0x08);
			s = tcpci_seen(&l, true);
			CHECK(s.cc1 == rd[c1] && s.cc2 == rd[c2], "whatever it was told to begin with");
			l = look(0x0e, cc, 0x0c);
			s = tcpci_seen(&l, false);
			CHECK(s.cc1 == rp[c1] && s.cc2 == rd[c2], "a role for each line");
			l = look(0x4a, cc | 0x30, 0x08);
			s = tcpci_seen(&l, false);
			CHECK(s.cc1 == TYPEC_CC_OPEN && s.cc2 == TYPEC_CC_OPEN, "still looking: nobody there");
		}
	}
	l = look(0x0a, 0, 0x04);
	CHECK(tcpci_seen(&l, true).vbus && !tcpci_seen(&l, false).vbus, "its VBUS bit counts for nothing with the detection off");
	l = look(0x0a, 0, 0x08);
	CHECK(!tcpci_seen(&l, true).vbus, "and for all with it on");

	l = look(0x0a, 0, 0xff);
	CHECK(tcpci_look_bad(&l) != NULL, "all ones");
	l = look(0x0a, 0, 0x48);
	CHECK(tcpci_look_bad(&l) != NULL, "still starting");
	l = look(0x0a, 0x02, 0x0c);
	CHECK(tcpci_look_bad(&l) == NULL, "a good one");
	l = look(0x4a, 0x20, 0x08);
	CHECK(tcpci_look_bad(&l) == NULL, "a port that looks for a partner");

	l = look(0x0a, 0, 8);
	CHECK(!tcpci_blind_to_sources(&l), "a sink on both lines sees a source");
	l = look(0x4a, 0x20, 8);
	CHECK(!tcpci_blind_to_sources(&l), "so does a chip that is looking");
	l = look(0x4f, 0x10, 8);
	CHECK(!tcpci_blind_to_sources(&l), "and one that found it was a sink");
	l = look(0x05, 0, 8);
	CHECK(tcpci_blind_to_sources(&l), "a source on both lines does not");
	l = look(0x0f, 0, 8);
	CHECK(tcpci_blind_to_sources(&l), "nor open ones");
	l = look(0x0e, 0, 8);
	CHECK(tcpci_blind_to_sources(&l), "nor one line alone: the plug may be on the other");
	l = look(0x4f, 0x00, 8);
	CHECK(tcpci_blind_to_sources(&l), "nor one that stopped looking as a source");

	CHECK(tcpci_vbus_mv(200) == 5000 && tcpci_vbus_mv(0x400 | 100) == 5000 && tcpci_vbus_mv(0x800 | 50) == 5000 && tcpci_vbus_mv(0) == 0 &&
	    tcpci_vbus_mv(0xf000) == 0, "VBUS in millivolts at each scale");
	CHECK(tcpci_u16((const uint8_t[]){ 0x79, 0x01 }) == 0x0179, "the low byte first");
	CHECK(tcpci_fault_text(0) == NULL && strstr(tcpci_fault_text(0x80), "reset") && strstr(tcpci_fault_text(0x04), "too high a voltage") &&
	    strstr(tcpci_fault_text(0x84), "too high a voltage"), "a fault in words");
}

int
main(void)
{
	in_and_out();
	glitches();
	replug();
	current();
	power();
	partners();
	offers();
	registers();
	printf("typec-port-test: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
