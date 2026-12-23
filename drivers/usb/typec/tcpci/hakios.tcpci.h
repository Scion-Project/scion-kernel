/* SPDX-License-Identifier: MIT-0 */
/*
 * What a standard USB Type-C port controller's registers mean (hakios.tcpci_regs.h), turned into what the port's own
 * rules want (../core/hakios.typec_port.h). Plain C, reads only what it is given and writes nothing:
 * tools/typec-port-test.sh.
 */
#ifndef _HAKIOS_TCPCI_H_
#define _HAKIOS_TCPCI_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.tcpci_regs.h"
#include "hakios.typec_port.h"

/* the registers of one look, as read */
struct tcpci_look {
	uint8_t tcpc_control, role_control, fault_control, power_control, cc_status, power_status, fault_status, extended_status,
	    alert_extended;
};

static inline struct tcpci_look
tcpci_look_of(const uint8_t b[TCPCI_LOOK_BYTES])
{
	return (struct tcpci_look){ b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8] };
}

/* two registers that make one number */
static inline uint16_t
tcpci_u16(const uint8_t b[2])
{
	return (uint16_t)(b[0] | b[1] << 8);
}

/*
 * NULL when the look can be believed, else why not. All ones is a bus nobody answers on; and a chip that is starting has
 * nothing to say yet.
 */
static inline const char *
tcpci_look_bad(const struct tcpci_look *l)
{
	if (l->power_status == 0xff) {
		return "the port controller reads as all ones";
	}
	if (l->power_status & TCPCI_PS_NOT_READY) {
		return "the port controller is still starting";
	}
	return NULL;
}

/*
 * Whether the chip shows a sink (Rd) on a line. After it found a partner by itself, CC_STATUS says it for both lines;
 * told a fixed role, ROLE_CONTROL does, line by line (the specification's 4.4.6.2: the bit in CC_STATUS is the result of
 * looking, not of being told).
 */
static inline bool
tcpci_shows_sink(const struct tcpci_look *l, uint8_t role_of_line)
{
	return (l->cc_status & TCPCI_CC_AS_SINK) || (!(l->role_control & TCPCI_ROLE_DRP) && role_of_line == TCPCI_ROLE_RD);
}

/*
 * One CC line. While the chip shows a sink, a line's two bits are the source's current; while it shows a source (Rp),
 * they are what pulls the line down. The fourth value there is not one of the specification's (a chip may use it for a
 * measurement of its own): it says nothing about a partner.
 */
static inline enum typec_cc
tcpci_cc(uint8_t bits, bool as_sink)
{
	static const enum typec_cc sink[] = { TYPEC_CC_OPEN, TYPEC_CC_RP_DEFAULT, TYPEC_CC_RP_1A5, TYPEC_CC_RP_3A };
	static const enum typec_cc source[] = { TYPEC_CC_OPEN, TYPEC_CC_RA, TYPEC_CC_RD, TYPEC_CC_OPEN };
	return (as_sink ? sink : source)[bits & 0x3u];
}

/* VBUS_VOLTAGE in millivolts: 25 a count, and the count halved (scale 1) or quartered (scale 2) by the chip */
static inline uint32_t
tcpci_vbus_mv(uint16_t v)
{
	uint32_t scale = (v >> 10) & 0x3u, mv = ((uint32_t)v & 0x3ffu) * 25u;
	return scale == 1 ? mv * 2 : scale == 2 ? mv * 4 : mv;
}

/*
 * What the port shows. Without the chip's own detection of VBUS the caller's `vbus_else` is taken: another chip's word.
 * A chip that is still looking has found no partner: both lines are open, whatever their bits say at that moment.
 */
static inline struct typec_seen
tcpci_seen(const struct tcpci_look *l, bool vbus_else)
{
	bool looking = (l->cc_status & TCPCI_CC_LOOKING) != 0;
	return (struct typec_seen){
		.vbus = l->power_status & TCPCI_PS_VBUS_KNOWN ? (l->power_status & TCPCI_PS_VBUS) != 0 : vbus_else,
		.cc1 = looking ? TYPEC_CC_OPEN : tcpci_cc(TCPCI_CC1(l->cc_status), tcpci_shows_sink(l, TCPCI_ROLE_CC1(l->role_control))),
		.cc2 = looking ? TYPEC_CC_OPEN : tcpci_cc(TCPCI_CC2(l->cc_status), tcpci_shows_sink(l, TCPCI_ROLE_CC2(l->role_control))),
	};
}

/*
 * A port on which a charger or a computer is not seen on both sides of the plug: a line shows no Rd, and the chip is not
 * looking for a partner by itself. A chip in its reset state is like that, or one that was left as a source.
 */
static inline bool
tcpci_blind_to_sources(const struct tcpci_look *l)
{
	return !(l->cc_status & TCPCI_CC_LOOKING) &&
	    !(tcpci_shows_sink(l, TCPCI_ROLE_CC1(l->role_control)) && tcpci_shows_sink(l, TCPCI_ROLE_CC2(l->role_control)));
}

/* the lowest fault of FAULT_STATUS in words; NULL for none */
static inline const char *
tcpci_fault_text(uint8_t fault_status)
{
	static const char *const text[8] = {
		"a command it did not understand", "too much current on VCONN", "too high a voltage on VBUS", "too much current on VBUS",
		"VBUS did not discharge when told to", "VBUS did not discharge by itself", "VBUS forced off from outside",
		"the port controller was reset",
	};
	for (unsigned i = 0; i < 8; i++) {
		if (fault_status & (1u << i)) {
			return text[i];
		}
	}
	return NULL;
}

#endif /* _HAKIOS_TCPCI_H_ */
