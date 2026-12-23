/* SPDX-License-Identifier: MIT-0 */
/*
 * What the Pixel 10's USB-C driver does at each look at the port: one turn reads the port controller, asks the port's
 * rules what it means, tells the USB link and the battery, and does what the step on the command line allows. Plain C:
 * the kernel's half (hakios.lga_usbc.c) hands in how to reach the hardware and calls lga_usbc_turn() again when it is
 * told to; tools/lga-usbc-test.sh hands in a made-up phone, cable and computer.
 *
 * The chips: the port controller is in the MAX77779 (../typec/max77779), and the repeater on D+ and D- is a TUSB2E11
 * (../typec/tusb2e11) with supplies from the power chips. docs/pixel10-usbc.md has the sources.
 */
#ifndef _HAKIOS_LGA_USBC_RUN_H_
#define _HAKIOS_LGA_USBC_RUN_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.max77779_tcpc.h"
#include "hakios.tusb2e11.h"
#include "hakios.typec_offer.h"
#include "hakios.typec_port.h"

/* lga_usbc=, each with all before it */
enum lga_usbc_step {
	LGA_USBC_OFF,
	LGA_USBC_LOOK,                  /* read and say */
	LGA_USBC_TELL,                  /* ... and tell the USB link and the battery. The last that writes nothing */
	LGA_USBC_POWER,                 /* ... the repeater's supplies turned on when found off, with a cable in */
	LGA_USBC_JOIN,                  /* ... D+ and D- joined to the connector when found apart */
	LGA_USBC_SINK,                  /* ... a sink on the CC lines when the port shows none */
	LGA_USBC_LISTEN,                /* ... the chip's interrupt instead of looking all the time */
	LGA_USBC_STEPS
};

/* the stock device tree: the connector's cc-debounce-time-ms, and the specification's own for the rest */
static const struct typec_timing lga_usbc_timing = {
	.cc_debounce_ms = 170, .pd_debounce_ms = 20, .bare_vbus_ms = TYPEC_BARE_VBUS_MS, .restless_ms = TYPEC_RESTLESS_MS,
	.power_lost_ms = TYPEC_POWER_LOST_MS,
};

#define LGA_USBC_IDLE_MS        500u            /* between looks with nothing plugged in ... */
#define LGA_USBC_ATTACHED_MS    250u            /* ... with a cable in ... */
#define LGA_USBC_LISTENING_MS   2000u           /* ... and with the interrupt, in case one is missed. Less than 3 s: the
	                                         * USB link that hears nothing of its cable for that long starts again */
#define LGA_USBC_FAILED_MS      1000u
#define LGA_USBC_SAY_FAILURES   60u             /* the first, and every so many after it */
#define LGA_USBC_UNSETTLED_MS   10000u          /* after a plug: the charger detection may still be running */
#define LGA_USBC_DETAIL_SOON_MS 1000u
#define LGA_USBC_DETAIL_MS      30000u
#define LGA_USBC_BLIND_MS       2000u           /* a port that shows no sink this long will not get one by itself */
#define LGA_USBC_RAMP_MS        10u             /* the repeater from its supplies to its first answer; the stock driver gives it 5 */
#define LGA_USBC_TRIES          3u              /* of one write that does not take, for each plug */
#define LGA_USBC_WAKES_A_TURN   200u            /* interrupts in ten seconds: more is a line that is stuck */

/*
 * The repeater's supplies that may be off, by the CPM's numbers, in the order the stock driver turns them on: 3.3 V, and the
 * 1.2 V that holds its reset line up. The third, 1.85 V, also feeds the screen's logic and the amplifiers and is always on in
 * the stock tree; it is on the second power chip, whose supplies the boot loader counts otherwise than Android
 * (docs/pixel10-usbc.md), so it is not asked about here.
 */
struct lga_usbc_supply {
	uint16_t rail;
	const char *name;
};

static const struct lga_usbc_supply lga_usbc_supplies[] = {
	{ 31, "LDO 19 (3.3 V)" },
	{ 23, "LDO 11 (1.2 V, its reset)" },
};
#define LGA_USBC_SUPPLIES       (sizeof(lga_usbc_supplies) / sizeof(lga_usbc_supplies[0]))

struct lga_usbc_ops {
	struct max77779_tcpc_io tcpc;
	struct tusb2e11_io repeater;
	const char *(*rail_on)(uint16_t rail, bool *on);        /* NULL, or why not */
	const char *(*rail_turn_on)(uint16_t rail);             /* ... only if off and at its stock voltage */
	const char *(*charger_sees_vbus)(bool *there);          /* the charger's word, for a port controller that is not looking */
	bool (*host)(void);                                     /* a computer has configured the USB link */
	void (*link)(bool there);                               /* the USB link's cable */
	int (*say)(const char *format, ...);
};

struct lga_usbc {
	const struct lga_usbc_ops *ops;
	uint32_t step;
	struct typec_port port;
	struct tcpci_look look;
	struct max77779_tcpc_detail detail;
	bool looked, detailed;                  /* the two above are filled in */
	uint64_t detail_at;
	uint32_t failures;                      /* in a row */
	const char *failure, *wet;              /* what was said last */
	bool no_host;                           /* asked: the link found no computer on this plug */
	bool path_asked;                        /* the way of the data to be looked at and said */
	bool listening, listen_off;             /* the chip's interrupt line is on; it is not wanted any more */
	uint64_t ramped_at;                     /* not asked before: its supplies were just turned on */
	uint32_t power_tries, join_tries, sink_tries, listen_tries;
	bool blind, blind_said;
	uint64_t blind_since;
	uint32_t wakes;                         /* interrupts since wakes_at */
	uint64_t wakes_at;
	bool offered;
	struct typec_offer offer;
	uint32_t powered, joins, sinks, resets;
};

static inline void
lga_usbc_init(struct lga_usbc *u, const struct lga_usbc_ops *ops, uint32_t step)
{
	*u = (struct lga_usbc){ .ops = ops, .step = step < LGA_USBC_STEPS ? step : LGA_USBC_STEPS - 1u, .path_asked = true };
	typec_port_init(&u->port, &lga_usbc_timing);
}

/* the USB link hears no computer though the cable is in: the way of the data is looked at, and the switch closed for a
 * charger too, if the charger detection was wrong about it */
static inline void
lga_usbc_no_host(struct lga_usbc *u)
{
	u->no_host = u->path_asked = true;
}

/*
 * What stands between the computer and the controller, as far as reading says: the first of the four that is wrong.
 * Anything not known is said as such and is not taken for wrong.
 */
static inline const char *
lga_usbc_path_text(const char *rail_why, const struct lga_usbc_supply *off, const char *rep_why, const struct tusb2e11_state *rep, bool joined)
{
	if (off != NULL) {
		return "the repeater is without a supply: no data";
	}
	if (rep_why == NULL && !tusb2e11_passes(rep)) {
		return "the repeater's port is switched off: no data";
	}
	if (!joined) {
		return "the switch at the connector is open: no data";
	}
	if (rail_why != NULL || rep_why != NULL) {
		return "the switch is closed; the repeater was not all read";
	}
	return "open all the way";
}

/* the first of the repeater's supplies that is off, or NULL; and why one could not be asked about */
static inline const char *
lga_usbc_supply_off(const struct lga_usbc *u, const struct lga_usbc_supply **off)
{
	*off = NULL;
	for (size_t i = 0; i < LGA_USBC_SUPPLIES && *off == NULL; i++) {
		bool on = false;
		const char *why = u->ops->rail_on(lga_usbc_supplies[i].rail, &on);

		if (why != NULL) {
			return why;
		}
		if (!on) {
			*off = &lga_usbc_supplies[i];
		}
	}
	return NULL;
}

static inline void
lga_usbc_say_path(struct lga_usbc *u)
{
	struct tusb2e11_state rep = { 0 };
	const struct lga_usbc_supply *off;
	bool joined = u->detail.usbsw == MAX77779_USBSW_JOINED;
	const char *rail_why = lga_usbc_supply_off(u, &off);
	/* without its supply it cannot answer, and an unpowered chip on the bus is not asked */
	const char *rep_why = off != NULL ? "it has no power" : tusb2e11_look(&u->ops->repeater, &rep);

	u->ops->say("lga_usbc: data: supplies: %s%s; repeater: %s", rail_why != NULL ? "not all read: " : off != NULL ? "off: " : "on",
	    rail_why != NULL ? rail_why : off != NULL ? off->name : "", rep_why != NULL ? rep_why : "answers");
	if (rep_why == NULL) {
		u->ops->say(" (revision %x, config %x, serial %x, port %x)", rep.revision, rep.global_config, rep.uart_port1, rep.config_port1);
	}
	u->ops->say("; switch %x (%s)\n", u->detail.usbsw, joined ? "closed" : "not on USB");
	u->ops->say("lga_usbc: data: %s\n", lga_usbc_path_text(rail_why, off, rep_why, &rep, joined));
}

/* everything read, in three lines: at the first look, on the console, and with an event */
static inline void
lga_usbc_say_state(const struct lga_usbc *u, int (*say)(const char *format, ...))
{
	const struct tcpci_look *l = &u->look;
	const struct max77779_tcpc_detail *d = &u->detail;

	if (!u->looked || !u->detailed) {
		say("lga_usbc: nothing read yet%s%s\n", u->failure != NULL ? ": " : "", u->failure != NULL ? u->failure : "");
		return;
	}
	say("lga_usbc: %s: %s, side %s, %u mA offered, VBUS %u mV; %u in, %u out\n", typec_state_text(u->port.state),
	    typec_kind_text(u->port.plug.kind), typec_side_text(u->port.plug.side),
	    typec_is_attached(&u->port) ? typec_current_ma(u->port.plug.rp) : 0, d->vbus_mv, u->port.attaches, u->port.detaches);
	say("lga_usbc: port: control %x role %x fault %x power %x, status cc %x power %x fault %x ext %x %x; PD messages taken: %x\n",
	    l->tcpc_control, l->role_control, l->fault_control, l->power_control, l->cc_status, l->power_status, l->fault_status,
	    l->extended_status, l->alert_extended, d->receive_detect);
	say("lga_usbc: chip: D+/D- %x SBU %x boost %x VCONN %x cc %x %x, status %x %x; charger detection %x, status %x %x\n", d->usbsw,
	    d->sbusw, d->extbst, d->vcon, d->cc_ctrl1, d->cc_ctrl2, d->cc_status1, d->cc_status2, d->bc_ctrl1, d->bc_status1,
	    d->bc_status2);
}

/* a turn that could not read: said once in a while, the link told nothing, the battery told nothing after a few */
static inline uint32_t
lga_usbc_failed(struct lga_usbc *u, const char *why)
{
	if (u->failures++ % LGA_USBC_SAY_FAILURES == 0 || why != u->failure) {
		u->ops->say("lga_usbc: the port was not read: %s (%u in a row)\n", why, u->failures);
	}
	u->failure = why;
	if (u->failures >= 3) {
		u->offered = false;
	}
	return LGA_USBC_FAILED_MS;
}

/* the faults and the signs of a wet connector: said when they change */
static inline void
lga_usbc_faults(struct lga_usbc *u, uint8_t before)
{
	const char *wet = u->detailed ? max77779_tcpc_wet(&u->look, &u->detail) : NULL;

	if (u->look.fault_status != before && u->look.fault_status != 0) {
		u->ops->say("lga_usbc: a fault: %s (%x)\n", tcpci_fault_text(u->look.fault_status), u->look.fault_status);
	}
	if (wet != u->wet) {
		u->ops->say("lga_usbc: the connector: %s\n", wet != NULL ? wet : "no sign of water any more");
		u->wet = wet;
	}
}

static inline void
lga_usbc_say_events(struct lga_usbc *u, uint32_t ev)
{
	if (ev & TYPEC_EV_DETACHED) {
		u->ops->say("lga_usbc: the cable is out\n");
	}
	if (ev & TYPEC_EV_ATTACHED) {
		u->ops->say("lga_usbc: a cable in: %s, side %s, %u mA offered\n", typec_kind_text(u->port.plug.kind),
		    typec_side_text(u->port.plug.side), typec_current_ma(u->port.plug.rp));
	}
	if (ev & TYPEC_EV_CURRENT) {
		u->ops->say("lga_usbc: %u mA offered now\n", typec_current_ma(u->port.plug.rp));
	}
	if (ev & TYPEC_EV_POWER_LOST) {
		u->ops->say("lga_usbc: the cable is in, its power gone: the source starts again, or is off\n");
	}
	if (ev & TYPEC_EV_POWER_BACK) {
		u->ops->say("lga_usbc: the source's power is back\n");
	}
	if (ev & TYPEC_EV_PARTNER_SINK) {
		u->ops->say("lga_usbc: something that wants power from the phone: none is given\n");
	}
	if (ev & TYPEC_EV_NO_POWER) {
		u->ops->say("lga_usbc: a source on the CC line and no power from it: a bad cable, a source that is off, or water\n");
	}
}

/*
 * Step 3: the repeater's supplies turned on, with a cable in. The boot loader does that only when it uses USB itself
 * (fastboot), so after an ordinary start they are thought to be off. False while the repeater is coming up.
 */
static inline bool
lga_usbc_power(struct lga_usbc *u, uint64_t now)
{
	const struct lga_usbc_supply *off;

	if (now < u->ramped_at) {
		return false;
	}
	if (u->step < LGA_USBC_POWER || u->port.state != TYPEC_ATTACHED || u->power_tries >= LGA_USBC_TRIES) {
		return true;
	}
	u->power_tries++;
	for (size_t i = 0; i < LGA_USBC_SUPPLIES && lga_usbc_supply_off(u, &off) == NULL && off != NULL; i++) {
		const char *why = u->ops->rail_turn_on(off->rail);

		u->ops->say("lga_usbc: the repeater's %s was off, turned on: %s\n", off->name, why != NULL ? why : "done");
		if (why != NULL) {
			break;
		}
		u->powered++;
		u->ramped_at = now + LGA_USBC_RAMP_MS;
	}
	return now >= u->ramped_at;
}

/* step 4: the switch closed, once the charger detection is through with the two lines. A wall charger has no use for it,
 * unless the link was told a cable is in and found nobody: then the detection may have been wrong */
static inline void
lga_usbc_join(struct lga_usbc *u)
{
	const char *why;

	if (u->step < LGA_USBC_JOIN || u->port.state != TYPEC_ATTACHED || !u->detailed || u->detail.usbsw == MAX77779_USBSW_JOINED ||
	    u->join_tries >= LGA_USBC_TRIES || (u->detail.bc_status1 & MAX77779_BC_RUNNING) ||
	    (max77779_tcpc_bc12(&u->detail) == TYPEC_BC12_DCP && !u->no_host)) {
		return;
	}
	u->join_tries++;
	why = max77779_tcpc_join(&u->ops->tcpc);
	u->ops->say("lga_usbc: D+ and D- joined to the connector (the switch was %x): %s\n", u->detail.usbsw, why != NULL ? why : "done");
	if (why == NULL) {
		u->joins++;
		u->detail.usbsw = MAX77779_USBSW_JOINED;
	}
}

/* step 5: a sink on both lines, only with nothing plugged in: changing what the port shows would end a plug that works */
static inline void
lga_usbc_sink(struct lga_usbc *u, uint64_t now)
{
	bool blind = tcpci_blind_to_sources(&u->look) && u->port.state == TYPEC_UNATTACHED;
	const char *why;

	if (!typec_held(blind, &u->blind, &u->blind_since, LGA_USBC_BLIND_MS, now)) {
		return;
	}
	if (u->step < LGA_USBC_SINK) {
		if (!u->blind_said) {
			u->blind_said = true;
			u->ops->say("lga_usbc: the port shows no sink on both CC lines (ROLE_CONTROL %x, CC_STATUS %x): a cable is only seen by "
			    "its VBUS, and a computer that wants to see a sink first gives none\n", u->look.role_control, u->look.cc_status);
		}
		return;
	}
	if (u->sink_tries >= LGA_USBC_TRIES) {
		return;
	}
	u->sink_tries++;
	why = max77779_tcpc_be_sink(&u->ops->tcpc);
	u->ops->say("lga_usbc: a sink on both CC lines (ROLE_CONTROL was %x, CC_STATUS %x): %s\n", u->look.role_control,
	    u->look.cc_status, why != NULL ? why : "done");
	if (why == NULL) {
		u->sinks++;
	}
}

/*
 * Step 6: the chip's interrupt line kept on. At the start of a turn, so that a change after the alerts are cleared pulls
 * the line again. A chip that was reset has its own masks back: they are set again.
 */
static inline const char *
lga_usbc_listen(struct lga_usbc *u)
{
	bool still = false;
	uint16_t seen;
	const char *why = NULL;

	if (u->step < LGA_USBC_LISTEN || u->listen_off || (!u->listening && u->listen_tries >= LGA_USBC_TRIES)) {
		return NULL;
	}
	if (u->listening) {
		why = max77779_tcpc_still_listening(&u->ops->tcpc, &still);
		if (why == NULL && still) {
			return max77779_tcpc_heard(&u->ops->tcpc, &seen);
		}
		if (why != NULL) {
			return why;
		}
		u->ops->say("lga_usbc: the port controller lost its interrupt masks: it was reset\n");
		u->resets++;
		u->listening = false;
		u->listen_tries = 0;
	}
	u->listen_tries++;
	why = max77779_tcpc_listen(&u->ops->tcpc);
	u->listening = why == NULL;
	u->ops->say("lga_usbc: the interrupt for the CC lines and VBUS: %s\n", why != NULL ? why : "on");
	return NULL;
}

/* the interrupt given up: from now on the port is looked at in time, as without step 6 */
static inline void
lga_usbc_unlisten(struct lga_usbc *u, const char *because)
{
	u->listen_off = true;
	if (u->listening) {
		const char *why = max77779_tcpc_deafen(&u->ops->tcpc);
		u->ops->say("lga_usbc: no interrupt any more: %s%s%s\n", because, why != NULL ? "; the chip's mask: " : "", why != NULL ? why : "");
	}
	u->listening = false;
}

/* a turn that an interrupt brought: false when there are more than a cable can make, and the line is to be left alone */
static inline bool
lga_usbc_woken(struct lga_usbc *u, uint64_t now)
{
	if (now - u->wakes_at >= 10000) {
		u->wakes_at = now;
		u->wakes = 0;
	}
	return ++u->wakes <= LGA_USBC_WAKES_A_TURN;
}

/* true while the details may still change by themselves: the first seconds of a plug */
static inline bool
lga_usbc_unsettled(const struct lga_usbc *u, uint64_t now)
{
	return typec_is_attached(&u->port) && now - u->port.since < LGA_USBC_UNSETTLED_MS;
}

static inline const char *
lga_usbc_read(struct lga_usbc *u, struct typec_seen *seen)
{
	struct tcpci_look l;
	bool charger = false;
	const char *why = max77779_tcpc_look(&u->ops->tcpc, &l);

	if (why == NULL) {
		why = tcpci_look_bad(&l);
	}
	if (why == NULL && !(l.power_status & TCPCI_PS_VBUS_KNOWN)) {
		why = u->ops->charger_sees_vbus(&charger);
	}
	if (why == NULL) {
		u->look = l;
		*seen = tcpci_seen(&l, charger);
	}
	return why;
}

/* one look at the port and what follows from it; how many milliseconds until the next. `now` in milliseconds */
static inline uint32_t
lga_usbc_turn(struct lga_usbc *u, uint64_t now)
{
	uint8_t faults = u->look.fault_status;
	struct typec_seen seen;
	enum typec_link link;
	bool first = !u->detailed;
	uint32_t ev, idle;
	const char *why = lga_usbc_listen(u);

	if (why == NULL) {
		why = lga_usbc_read(u, &seen);
	}
	if (why != NULL) {
		return lga_usbc_failed(u, why);
	}
	if (u->failures != 0) {
		u->ops->say("lga_usbc: the port is read again after %u failures\n", u->failures);
		u->failures = 0;
		u->failure = NULL;
	}
	u->looked = true;
	ev = typec_port_look(&u->port, &seen, now);
	if (ev & (TYPEC_EV_ATTACHED | TYPEC_EV_DETACHED)) {
		u->power_tries = u->join_tries = u->sink_tries = 0;
		u->no_host = false;
		u->path_asked = u->path_asked || (ev & TYPEC_EV_ATTACHED);
	}
	if (first || ev != 0 || u->path_asked ||
	    now - u->detail_at >= (lga_usbc_unsettled(u, now) ? LGA_USBC_DETAIL_SOON_MS : LGA_USBC_DETAIL_MS)) {
		why = max77779_tcpc_detail(&u->ops->tcpc, &u->look, &u->detail);
		if (why != NULL) {
			u->ops->say("lga_usbc: the chip's own registers were not read: %s\n", why);
		}
		u->detailed = u->detailed || why == NULL;
		u->detail_at = now;
	}
	lga_usbc_say_events(u, ev);
	if ((first && u->detailed) || (ev & TYPEC_EV_ATTACHED)) {
		lga_usbc_say_state(u, u->ops->say);
	}
	lga_usbc_faults(u, faults);
	if (u->path_asked && u->detailed && lga_usbc_power(u, now)) {
		u->path_asked = false;
		lga_usbc_say_path(u);
	}
	lga_usbc_join(u);
	lga_usbc_sink(u, now);

	u->offered = u->step >= LGA_USBC_TELL && u->port.state == TYPEC_ATTACHED;
	if (u->offered) {
		u->offer = typec_offer_of(&u->port.plug, u->detailed ? max77779_tcpc_bc12(&u->detail) : TYPEC_BC12_NOT_KNOWN, u->ops->host(),
		    u->detail.vbus_mv);
	}
	link = typec_port_link(&u->port, now);
	if (u->step >= LGA_USBC_TELL && link != TYPEC_LINK_SAY_NOTHING) {
		u->ops->link(link == TYPEC_LINK_THERE);
	}
	idle = u->listening ? LGA_USBC_LISTENING_MS : typec_is_attached(&u->port) ? LGA_USBC_ATTACHED_MS : LGA_USBC_IDLE_MS;
	if (lga_usbc_unsettled(u, now) && idle > LGA_USBC_DETAIL_SOON_MS) {
		idle = LGA_USBC_DETAIL_SOON_MS;         /* the charger detection's end pulls no line this kernel listens to */
	}
	return typec_port_wait_ms(&u->port, idle);
}

#endif /* _HAKIOS_LGA_USBC_RUN_H_ */
