/* SPDX-License-Identifier: MIT-0 */
/*
 * The USB-C port controller in Maxim's MAX77779 (the Pixel 10's): the standard's registers (../tcpci) and Maxim's own,
 * read into one picture, and the three things that may be written, each through the gate
 * (hakios.max77779_tcpc_gate.h). Plain C, no kernel headers: tools/lga-usbc-test.sh runs it against a made-up chip. It
 * keeps no state and says nothing.
 *
 *   max77779_tcpc_identify()     is this the chip
 *   max77779_tcpc_look()         the nine bytes a look at the port is made of
 *   max77779_tcpc_detail()       what stands around it: the switch, the charger detection, VBUS measured, wet or not
 *   max77779_tcpc_join()         D+ and D- joined to the connector (USBSW_CTRL)
 *   max77779_tcpc_be_sink()      a sink on both CC lines (ROLE_CONTROL)
 *   max77779_tcpc_listen()       the chip's interrupt line for the CC lines and VBUS alone; _heard() clears it
 *
 * Every write is read back: a chip that took none of it is a failure, not a hope.
 */
#ifndef _HAKIOS_MAX77779_TCPC_H_
#define _HAKIOS_MAX77779_TCPC_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.max77779_tcpc_gate.h"
#include "hakios.max77779_tcpc_regs.h"
#include "hakios.tcpci.h"
#include "hakios.typec_offer.h"

struct max77779_tcpc_io {
	const char *(*read)(void *ctx, uint16_t reg, uint8_t *buf, size_t n);          /* NULL, or why not */
	const char *(*write)(void *ctx, uint16_t reg, const uint8_t *buf, size_t n);
	void *ctx;
};

struct max77779_tcpc_id {
	uint16_t vendor, product, revision;
};

struct max77779_tcpc_detail {
	uint8_t usbsw, sbusw, extbst, vcon, cc_ctrl1, cc_ctrl2, bc_ctrl1;
	uint8_t cc_status1, cc_status2;
	uint8_t bc_status1, bc_status2;
	uint8_t receive_detect;
	uint32_t vbus_mv;                       /* 0 when the chip does not measure it */
};

static inline const char *
max77779_tcpc_identify(const struct max77779_tcpc_io *io, struct max77779_tcpc_id *id)
{
	uint8_t b[6];
	const char *why = io->read(io->ctx, TCPCI_VENDOR_ID, b, sizeof(b));

	if (why != NULL) {
		return why;
	}
	*id = (struct max77779_tcpc_id){ tcpci_u16(b), tcpci_u16(b + 2), tcpci_u16(b + 4) };
	return (id->product & 0xffu) == MAX77779_TCPC_PRODUCT ? NULL : "what answers is not a MAX77779's port controller";
}

static inline const char *
max77779_tcpc_look(const struct max77779_tcpc_io *io, struct tcpci_look *l)
{
	uint8_t b[TCPCI_LOOK_BYTES];
	const char *why = io->read(io->ctx, TCPCI_LOOK_FIRST, b, sizeof(b));

	if (why == NULL) {
		*l = tcpci_look_of(b);
	}
	return why;
}

static inline const char *
max77779_tcpc_detail(const struct max77779_tcpc_io *io, const struct tcpci_look *l, struct max77779_tcpc_detail *d)
{
	uint8_t c[MAX77779_CTRL_BYTES], cc[2], bc[2], v[2], rx;
	const char *why;

	if ((why = io->read(io->ctx, MAX77779_CTRL_FIRST, c, sizeof(c))) != NULL ||
	    (why = io->read(io->ctx, MAX77779_CC_STATUS1, cc, sizeof(cc))) != NULL ||
	    (why = io->read(io->ctx, MAX77779_BC_STATUS1, bc, sizeof(bc))) != NULL ||
	    (why = io->read(io->ctx, TCPCI_VBUS_VOLTAGE, v, sizeof(v))) != NULL ||
	    (why = io->read(io->ctx, TCPCI_RECEIVE_DETECT, &rx, 1)) != NULL) {
		return why;
	}
	*d = (struct max77779_tcpc_detail){
		.vcon = c[MAX77779_VCON_CTRL - MAX77779_CTRL_FIRST],
		.cc_ctrl1 = c[MAX77779_CC_CTRL1 - MAX77779_CTRL_FIRST],
		.cc_ctrl2 = c[MAX77779_CC_CTRL2 - MAX77779_CTRL_FIRST],
		.bc_ctrl1 = c[MAX77779_BC_CTRL1 - MAX77779_CTRL_FIRST],
		.extbst = c[MAX77779_EXTBST_CTRL - MAX77779_CTRL_FIRST],
		.usbsw = c[MAX77779_USBSW_CTRL - MAX77779_CTRL_FIRST],
		.sbusw = c[MAX77779_SBUSW_CTRL - MAX77779_CTRL_FIRST],
		.cc_status1 = cc[0], .cc_status2 = cc[1],
		.bc_status1 = bc[0], .bc_status2 = bc[1],
		.receive_detect = rx,
		.vbus_mv = l->power_control & TCPCI_POWER_NO_VBUS_MONITOR ? 0 : tcpci_vbus_mv(tcpci_u16(v)),
	};
	return NULL;
}

/* what the charger detection found; not known while it runs, or when it never found the data pins joined */
static inline enum typec_bc12
max77779_tcpc_bc12(const struct max77779_tcpc_detail *d)
{
	static const enum typec_bc12 found[] = { TYPEC_BC12_NOT_KNOWN, TYPEC_BC12_SDP, TYPEC_BC12_CDP, TYPEC_BC12_DCP };

	if (d->bc_status1 & (MAX77779_BC_RUNNING | MAX77779_BC_NO_CONTACT)) {
		return TYPEC_BC12_NOT_KNOWN;
	}
	return found[MAX77779_BC_TYPE(d->bc_status1)];
}

/*
 * Signs of a wet connector that can be read without measuring: the measurement needs currents put on the pins, which is
 * writing, and Android's work. The first two are what somebody before this kernel left on; the third is the chip's own
 * comparator, in the value the standard has no meaning for. NULL for none.
 */
static inline const char *
max77779_tcpc_wet(const struct tcpci_look *l, const struct max77779_tcpc_detail *d)
{
	if (d->cc_ctrl1 & MAX77779_CC_DRY_WATCH) {
		return "the chip was left waiting for a dry connector";
	}
	if (MAX77779_CC_MEASURING(d->cc_ctrl2) != 0) {
		return "a measuring current was left on the CC lines";
	}
	if ((!tcpci_shows_sink(l, TCPCI_ROLE_CC1(l->role_control)) && TCPCI_CC1(l->cc_status) == 3) ||
	    (!tcpci_shows_sink(l, TCPCI_ROLE_CC2(l->role_control)) && TCPCI_CC2(l->cc_status) == 3)) {
		return "the chip's wet-connector comparator tripped on a CC line";
	}
	return NULL;
}

/* a write that passed the gate, and what the register holds after it is what was written */
static inline const char *
max77779_tcpc_write_checked(const struct max77779_tcpc_io *io, uint16_t reg, const uint8_t *b, size_t n)
{
	uint8_t now[2] = { 0, 0 };
	const char *why = max77779_tcpc_gate(reg, b, n);

	if (why != NULL || (why = io->write(io->ctx, reg, b, n)) != NULL || (why = io->read(io->ctx, reg, now, n)) != NULL) {
		return why;
	}
	return now[0] == b[0] && (n < 2 || now[1] == b[1]) ? NULL : "the port controller did not keep what was written";
}

static inline const char *
max77779_tcpc_join(const struct max77779_tcpc_io *io)
{
	const uint8_t v = MAX77779_USBSW_JOINED;
	return max77779_tcpc_write_checked(io, MAX77779_USBSW_CTRL, &v, 1);
}

static inline const char *
max77779_tcpc_be_sink(const struct max77779_tcpc_io *io)
{
	const uint8_t v = TCPCI_ROLE_SINK;
	return max77779_tcpc_write_checked(io, TCPCI_ROLE_CONTROL, &v, 1);
}

/* the two alerts seen so far cleared: the line can come up for the next change. *seen: which of all alerts were set */
static inline const char *
max77779_tcpc_heard(const struct max77779_tcpc_io *io, uint16_t *seen)
{
	uint8_t b[2];
	const char *why = io->read(io->ctx, TCPCI_ALERT, b, sizeof(b));

	if (why != NULL) {
		return why;
	}
	*seen = tcpci_u16(b);
	b[0] = (uint8_t)(*seen & MAX77779_TCPC_ALERTS);
	b[1] = 0;
	if (b[0] == 0) {
		return NULL;
	}
	why = max77779_tcpc_gate(TCPCI_ALERT, b, sizeof(b));
	return why != NULL ? why : io->write(io->ctx, TCPCI_ALERT, b, sizeof(b));
}

/* the interrupt line for the CC lines and VBUS, and nothing else. The masks first, then what is old cleared */
static inline const char *
max77779_tcpc_listen(const struct max77779_tcpc_io *io)
{
	const uint8_t power = TCPCI_PS_VBUS, alerts[2] = { MAX77779_TCPC_ALERTS, 0 };
	const char *why = max77779_tcpc_write_checked(io, TCPCI_POWER_STATUS_MASK, &power, 1);
	uint16_t seen;

	if (why == NULL) {
		why = max77779_tcpc_write_checked(io, TCPCI_ALERT_MASK, alerts, sizeof(alerts));
	}
	return why != NULL ? why : max77779_tcpc_heard(io, &seen);
}

static inline const char *
max77779_tcpc_deafen(const struct max77779_tcpc_io *io)
{
	const uint8_t none[2] = { 0, 0 };
	return max77779_tcpc_write_checked(io, TCPCI_ALERT_MASK, none, sizeof(none));
}

/* false once the chip has been reset behind this kernel's back: its masks are its own again */
static inline const char *
max77779_tcpc_still_listening(const struct max77779_tcpc_io *io, bool *still)
{
	uint8_t b[3];
	const char *why = io->read(io->ctx, TCPCI_ALERT_MASK, b, sizeof(b));

	if (why == NULL) {
		*still = tcpci_u16(b) == MAX77779_TCPC_ALERTS && b[2] == TCPCI_PS_VBUS;
	}
	return why;
}

#endif /* _HAKIOS_MAX77779_TCPC_H_ */
