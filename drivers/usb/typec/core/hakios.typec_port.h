/* SPDX-License-Identifier: MIT-0 */
/*
 * A USB-C port as a phone that takes power sees it, whatever chip reads its lines: is something plugged in, which way
 * round, how much current is offered, and what the USB link should believe. Plain C, no kernel headers and no registers:
 * tools/typec-port-test.sh runs it on a computer with a made-up cable. A chip's driver fills in struct typec_seen at
 * each look and calls typec_port_look(); it is told what changed, and how soon to look again.
 *
 * The rules are the USB Type-C specification's for a sink (release 2.x, 4.5.2.2 and 4.11: the states Unattached.SNK,
 * AttachWait.SNK, Attached.SNK, DebugAccessory.SNK), and where a phone in somebody's hands needs more than the
 * specification says, the comment beside it says why:
 *   in      one stable reading of the two CC lines for typec_timing.cc_debounce_ms with VBUS there
 *   out     VBUS gone for typec_timing.pd_debounce_ms. If a CC line still shows a source, the cable is in and the source
 *           is restarting its power (a USB-PD hard reset does): TYPEC_POWER_LOST until VBUS is back
 *   side    the one CC line with a source on it. A plug on the other side than before was pulled and turned round,
 *           however short the time between two looks was: it counts as out and in again
 *   current the source's pull-up says 500 mA (default), 1.5 A or 3 A. Less is believed at once, more after it held
 *
 * Nothing here gives power to anything. A partner that wants power from the phone (a memory stick, a headphone adapter)
 * is only seen (TYPEC_PARTNER_SINK).
 */
#ifndef _HAKIOS_TYPEC_PORT_H_
#define _HAKIOS_TYPEC_PORT_H_

#include <stdbool.h>
#include <stdint.h>

/* what one CC line shows; the three sources in the order of their current */
enum typec_cc { TYPEC_CC_OPEN, TYPEC_CC_RA, TYPEC_CC_RD, TYPEC_CC_RP_DEFAULT, TYPEC_CC_RP_1A5, TYPEC_CC_RP_3A };

struct typec_seen {
	bool vbus;
	enum typec_cc cc1, cc2;
};

struct typec_timing {
	uint16_t cc_debounce_ms;        /* tCCDebounce, 100 to 200 */
	uint16_t pd_debounce_ms;        /* tPDDebounce, 10 to 20; also for the current (tRpValueChange, 10 to 20) */
	uint16_t bare_vbus_ms;          /* VBUS with no source on a CC line this long: a cable that has no pull-up */
	uint16_t restless_ms;           /* VBUS there this long and the lines never still: taken as they are */
	uint16_t power_lost_ms;         /* a source without VBUS for longer than any restart of its power */
};

/* the hard reset's longest pause: tSafe0V 650 ms and tSrcRecover 1000 ms, with a second to spare (USB-PD 3.x, 7.1.5) */
#define TYPEC_POWER_LOST_MS     3000u
#define TYPEC_RESTLESS_MS       1000u
#define TYPEC_BARE_VBUS_MS      500u

enum typec_state {
	TYPEC_UNATTACHED,
	TYPEC_ATTACH_WAIT,
	TYPEC_ATTACHED,
	TYPEC_POWER_LOST,               /* attached, the source is there, its VBUS is not */
	TYPEC_PARTNER_SINK,             /* a device that wants power from the phone, and gets none */
};

enum typec_kind {
	TYPEC_KIND_NONE,
	TYPEC_KIND_SOURCE,              /* a charger or a computer */
	TYPEC_KIND_DEBUG,               /* a source on both lines: a debug accessory. Shown; nothing acts on it */
	TYPEC_KIND_BARE,                /* VBUS and no source on a line: a cable without the pull-up it should have */
};

enum typec_side { TYPEC_SIDE_UNKNOWN, TYPEC_SIDE_CC1, TYPEC_SIDE_CC2 };

/* what a look brought, as bits */
#define TYPEC_EV_ATTACHED       (1u << 0)
#define TYPEC_EV_DETACHED       (1u << 1)
#define TYPEC_EV_CURRENT        (1u << 2)       /* the current offered changed */
#define TYPEC_EV_POWER_LOST     (1u << 3)
#define TYPEC_EV_POWER_BACK     (1u << 4)
#define TYPEC_EV_PARTNER_SINK   (1u << 5)
#define TYPEC_EV_NO_POWER       (1u << 6)       /* a source on a line and no VBUS for power_lost_ms: said once */

struct typec_plug {
	enum typec_kind kind;
	enum typec_side side;
	enum typec_cc rp;               /* the current offered, TYPEC_CC_RP_*; TYPEC_CC_OPEN with TYPEC_KIND_BARE */
};

struct typec_port {
	struct typec_timing t;
	enum typec_state state;
	struct typec_plug plug;         /* while attached; what is waited for in TYPEC_ATTACH_WAIT */
	enum typec_cc more;             /* a higher current seen, not believed yet */
	bool more_seen, low_seen, open_seen, vbus_seen, said_no_power, ever_attached;
	uint64_t since;                 /* when the state, or what is waited for, began */
	uint64_t low_at, open_at, vbus_at, more_at;
	uint32_t attaches, detaches, restarts;
};

/* what the USB link is told about its cable */
enum typec_link {
	TYPEC_LINK_SAY_NOTHING,         /* not known: a link that hears nothing looks after itself */
	TYPEC_LINK_GONE,
	TYPEC_LINK_THERE,
};

static inline bool
typec_is_source(enum typec_cc cc)
{
	return cc >= TYPEC_CC_RP_DEFAULT;
}

static inline uint32_t
typec_current_ma(enum typec_cc rp)
{
	switch (rp) {
	case TYPEC_CC_RP_3A: return 3000;
	case TYPEC_CC_RP_1A5: return 1500;
	default: return 500;            /* "default USB power": 500 mA is what every port has to give a configured device */
	}
}

/*
 * What two lines and VBUS mean at one moment. A source on both lines is a debug accessory (specification, table B-2):
 * there the stronger pull-up marks the plug's CC line, and the pair says the current: 3 A with 1.5 A is the default, 3 A
 * with default is 3 A, 1.5 A with default is 1.5 A. Two alike say no side.
 */
static inline struct typec_plug
typec_plug_of(const struct typec_seen *s)
{
	struct typec_plug p = { TYPEC_KIND_NONE, TYPEC_SIDE_UNKNOWN, TYPEC_CC_OPEN };
	bool one = typec_is_source(s->cc1), two = typec_is_source(s->cc2);

	if (one && two) {
		enum typec_cc high = s->cc1 > s->cc2 ? s->cc1 : s->cc2, low = s->cc1 > s->cc2 ? s->cc2 : s->cc1;
		p.kind = TYPEC_KIND_DEBUG;
		p.side = s->cc1 == s->cc2 ? TYPEC_SIDE_UNKNOWN : s->cc1 > s->cc2 ? TYPEC_SIDE_CC1 : TYPEC_SIDE_CC2;
		p.rp = low == TYPEC_CC_RP_DEFAULT ? high : TYPEC_CC_RP_DEFAULT;
	} else if (one || two) {
		p.kind = TYPEC_KIND_SOURCE;
		p.side = one ? TYPEC_SIDE_CC1 : TYPEC_SIDE_CC2;
		p.rp = one ? s->cc1 : s->cc2;
	} else if (s->vbus) {
		p.kind = TYPEC_KIND_BARE;
	}
	return p;
}

/* a device that wants power is on the port: it pulls one line, or both, down */
static inline bool
typec_wants_power(const struct typec_seen *s)
{
	return !s->vbus && (s->cc1 == TYPEC_CC_RD || s->cc2 == TYPEC_CC_RD);
}

static inline void
typec_port_init(struct typec_port *p, const struct typec_timing *t)
{
	*p = (struct typec_port){ .t = *t };
}

static inline bool
typec_is_attached(const struct typec_port *p)
{
	return p->state == TYPEC_ATTACHED || p->state == TYPEC_POWER_LOST;
}

/* true once `is` has been so for ms; *seen and *at are its memory */
static inline bool
typec_held(bool is, bool *seen, uint64_t *at, uint32_t ms, uint64_t now)
{
	if (!is) {
		*seen = false;
		return false;
	}
	if (!*seen) {
		*seen = true;
		*at = now;
	}
	return now - *at >= ms;
}

static inline uint32_t
typec_detach(struct typec_port *p, uint64_t now)
{
	p->state = TYPEC_UNATTACHED;
	p->plug = (struct typec_plug){ TYPEC_KIND_NONE, TYPEC_SIDE_UNKNOWN, TYPEC_CC_OPEN };
	p->since = now;
	p->low_seen = p->open_seen = p->vbus_seen = p->more_seen = p->said_no_power = false;
	p->detaches++;
	return TYPEC_EV_DETACHED;
}

/* the current while attached: less at once, more once it has held */
static inline uint32_t
typec_current_look(struct typec_port *p, const struct typec_plug *is, uint64_t now)
{
	if (is->rp < p->plug.rp) {
		p->plug.rp = is->rp;
		p->more_seen = false;
		return TYPEC_EV_CURRENT;
	}
	if (p->more_seen && p->more != is->rp) {
		p->more_seen = false;           /* yet another one: its time starts now */
	}
	p->more = is->rp;
	if (typec_held(is->rp > p->plug.rp, &p->more_seen, &p->more_at, p->t.pd_debounce_ms, now)) {
		p->plug.rp = is->rp;
		p->more_seen = false;
		return TYPEC_EV_CURRENT;
	}
	return 0;
}

static inline uint32_t
typec_look_attached(struct typec_port *p, const struct typec_seen *s, uint64_t now)
{
	struct typec_plug is = typec_plug_of(s);
	bool source = is.kind == TYPEC_KIND_SOURCE || is.kind == TYPEC_KIND_DEBUG;
	bool was_source = p->plug.kind == TYPEC_KIND_SOURCE || p->plug.kind == TYPEC_KIND_DEBUG;
	uint32_t ev = 0;

	if (source && p->plug.side != TYPEC_SIDE_UNKNOWN && is.side != TYPEC_SIDE_UNKNOWN && is.side != p->plug.side) {
		return typec_detach(p, now);            /* turned round: it was out, whether a look saw that or not */
	}
	if (typec_held(!s->vbus, &p->low_seen, &p->low_at, p->t.pd_debounce_ms, now)) {
		if (!source) {
			return typec_detach(p, now);
		}
		if (p->state == TYPEC_ATTACHED) {
			p->state = TYPEC_POWER_LOST;
			p->since = now;
			return TYPEC_EV_POWER_LOST;
		}
		if (!p->said_no_power && now - p->since >= p->t.power_lost_ms) {
			p->said_no_power = true;
			return TYPEC_EV_NO_POWER;
		}
		return 0;
	}
	if (s->vbus && p->state == TYPEC_POWER_LOST) {
		p->state = TYPEC_ATTACHED;
		p->since = now;
		p->said_no_power = false;
		p->restarts++;
		ev |= TYPEC_EV_POWER_BACK;
	}
	/*
	 * The source's pull-up gone and VBUS still there: a plug pulled out, and the phone's own capacitors holding VBUS up for
	 * as long as half a second. Waiting for VBUS alone would miss a plug that is back before then.
	 */
	if (typec_held(was_source && !source, &p->open_seen, &p->open_at, p->t.cc_debounce_ms, now)) {
		return ev | typec_detach(p, now);
	}
	if (source) {
		if (!was_source || p->plug.side == TYPEC_SIDE_UNKNOWN) {
			p->plug.side = is.side;         /* a line that shows its source late */
		}
		p->plug.kind = is.kind;
		ev |= typec_current_look(p, &is, now);
	}
	return ev;
}

static inline uint32_t
typec_look_waiting(struct typec_port *p, const struct typec_seen *s, uint64_t now)
{
	struct typec_plug is = typec_plug_of(s);
	bool still;
	uint32_t need;

	if (is.kind == TYPEC_KIND_NONE) {
		if (typec_held(true, &p->open_seen, &p->open_at, p->t.pd_debounce_ms, now)) {
			p->state = TYPEC_UNATTACHED;
			p->since = now;
			p->open_seen = p->vbus_seen = p->said_no_power = false;
		}
		return 0;
	}
	p->open_seen = false;
	if (is.kind != p->plug.kind || is.side != p->plug.side) {
		p->since = now;                         /* another reading: its time starts now */
	}
	p->plug = is;
	need = is.kind == TYPEC_KIND_BARE ? p->t.bare_vbus_ms : p->t.cc_debounce_ms;
	still = now - p->since >= need;
	if (typec_held(s->vbus, &p->vbus_seen, &p->vbus_at, p->t.restless_ms, now)) {
		still = true;                           /* lines that never settle must not keep the link down for ever */
	}
	if (still && s->vbus) {
		p->state = TYPEC_ATTACHED;
		p->since = now;
		p->low_seen = p->open_seen = p->vbus_seen = p->more_seen = p->said_no_power = false;
		p->ever_attached = true;
		p->attaches++;
		return TYPEC_EV_ATTACHED;
	}
	if (!s->vbus && !p->said_no_power && now - p->since >= p->t.power_lost_ms) {
		p->said_no_power = true;
		return TYPEC_EV_NO_POWER;
	}
	return 0;
}

/* one look at the port, `now` in milliseconds and never going back: TYPEC_EV_* */
static inline uint32_t
typec_port_look(struct typec_port *p, const struct typec_seen *s, uint64_t now)
{
	if (typec_is_attached(p)) {
		return typec_look_attached(p, s, now);
	}
	if (p->state == TYPEC_ATTACH_WAIT) {
		return typec_look_waiting(p, s, now);
	}
	if (typec_wants_power(s)) {
		if (p->state != TYPEC_PARTNER_SINK) {
			p->state = TYPEC_PARTNER_SINK;
			p->since = now;
			return TYPEC_EV_PARTNER_SINK;
		}
		return 0;
	}
	p->state = TYPEC_UNATTACHED;
	p->plug = typec_plug_of(s);
	if (p->plug.kind != TYPEC_KIND_NONE) {
		p->state = TYPEC_ATTACH_WAIT;
		p->since = now;
		p->open_seen = p->vbus_seen = false;
		(void)typec_held(s->vbus, &p->vbus_seen, &p->vbus_at, 0, now);
	}
	return 0;
}

/* how soon to look again: `idle` ms while nothing is being waited for */
static inline uint32_t
typec_port_wait_ms(const struct typec_port *p, uint32_t idle)
{
	uint32_t soon = idle;

	if (p->state == TYPEC_ATTACH_WAIT) {
		soon = p->said_no_power ? idle : p->t.cc_debounce_ms / 4;
	} else if (p->low_seen && p->state == TYPEC_ATTACHED) {
		soon = p->t.pd_debounce_ms;
	} else if (typec_is_attached(p) && (p->open_seen || p->more_seen)) {
		soon = p->t.pd_debounce_ms;
	}
	return soon < idle ? soon : idle;
}

/*
 * What the USB link is told at a look that could be made; at one that could not, it is told nothing. Told "gone" it goes
 * down until it is told "there", so "gone" is only said where "there" has been seen to come: never before the first
 * plug, and not when a source shows on a CC line and its VBUS never does, which may be a wrong reading. A link that is
 * told nothing looks after itself.
 */
static inline enum typec_link
typec_port_link(const struct typec_port *p, uint64_t now)
{
	switch (p->state) {
	case TYPEC_ATTACHED:
		return TYPEC_LINK_THERE;
	case TYPEC_POWER_LOST:
		return now - p->since < p->t.power_lost_ms ? TYPEC_LINK_GONE : TYPEC_LINK_SAY_NOTHING;
	case TYPEC_ATTACH_WAIT:
		return p->ever_attached && !p->said_no_power ? TYPEC_LINK_GONE : TYPEC_LINK_SAY_NOTHING;
	default:
		return p->ever_attached ? TYPEC_LINK_GONE : TYPEC_LINK_SAY_NOTHING;
	}
}

static inline const char *
typec_side_text(enum typec_side side)
{
	return side == TYPEC_SIDE_CC1 ? "CC1" : side == TYPEC_SIDE_CC2 ? "CC2, turned round" : "not known";
}

static inline const char *
typec_kind_text(enum typec_kind kind)
{
	static const char *const text[] = { "nothing", "a source", "a debug accessory", "VBUS with no source on a CC line" };
	return text[kind];
}

static inline const char *
typec_state_text(enum typec_state state)
{
	static const char *const text[] = { "nothing plugged in", "something coming in", "plugged in", "plugged in, its power gone",
		"a device that wants power (not given)" };
	return text[state];
}

#endif /* _HAKIOS_TYPEC_PORT_H_ */
