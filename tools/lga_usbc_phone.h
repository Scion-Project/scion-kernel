/* SPDX-License-Identifier: MIT-0 */
/*
 * A made-up Pixel 10 as far as its USB-C connector goes, for tools/lga_usbc_test.c: the port controller in the MAX77779,
 * the repeater and its supply, the switch, the pad and the GIC line, the USB link of hakios.dwc3_link.c, and outside the
 * phone a cable with a computer, a charger or a stick at its other end. Time goes in milliseconds, one phone_ms() each.
 *
 * The model is as strict as is known, and no stricter: it counts every write that is not one of the eight, a write that
 * is not wanted at that moment, and the bus used without its lock. How the real chip answers is not known here: the
 * registers' meaning is the specification's and Google's sources' (docs/pixel10-usbc.md).
 */
#ifndef LGA_USBC_PHONE_H
#define LGA_USBC_PHONE_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum far_end { FAR_NOTHING, FAR_COMPUTER, FAR_CHARGING_PORT, FAR_CHARGER, FAR_STICK, FAR_DEBUG };

struct phone {
	uint32_t ms;
	/* the cable */
	enum far_end far;
	bool turned, no_rp;             /* the plug on CC2; a cable without its pull-up */
	unsigned rp;                    /* 1 default, 2 1.5 A, 3 3 A */
	bool far_power;                 /* the source's VBUS is on (off for a moment in a hard reset) */
	uint32_t vbus_holds;            /* ms VBUS stays up in the phone after the plug is out */
	uint32_t vbus_until;
	bool vbus;
	/* the port controller */
	uint8_t reg[256];
	bool dead, ones;                /* the bus answers nothing; or all ones */
	uint8_t written[64][3];         /* register, value, count */
	unsigned writes, wrong, reads;
	bool frozen_switch;             /* USBSW_CTRL does not keep what is written */
	uint32_t bc_done_at;            /* the charger detection's end; 0: none under way */
	bool bc_wrong;                  /* it takes the computer for a charger */
	/* the interrupt's way */
	bool pad_on, attached, masked, lose_irqs;
	unsigned handled, pad_dones;
	void (*handler)(void *, uint32_t);
	void *ctx;
	/* the repeater */
	bool rail33, rail12, rail_known, rail_refused, repeater_off, i2c_ready;
	unsigned rail_asks;             /* to turn them on */
	uint32_t powered_at;            /* the last one came on */
	unsigned i2c_asked;
	/* the USB link, after hakios.dwc3_link.c */
	int link_told, link_seen;       /* -1 not known */
	uint32_t told_at, quiet_since, configured_at;
	bool link_stopped, configured;
	unsigned link_restarts, link_stops, quiet_restarts, sessions;
	void (*no_host)(void);
};

static struct phone ph;

static bool
phone_source(void)
{
	return ph.far == FAR_COMPUTER || ph.far == FAR_CHARGING_PORT || ph.far == FAR_CHARGER || ph.far == FAR_DEBUG;
}

/* what one line of the phone's shows the other side: Rd when told so, or while a chip that looks for a partner has found one */
static bool
phone_shows_rd(unsigned line)
{
	unsigned role = ph.reg[0x1a], told = (role >> (2 * line)) & 3;
	return (role & 0x40) ? (ph.reg[0x1d] & 0x10) != 0 : told == 2;
}

/* the lines, VBUS and the chip's four status registers after them */
static void
phone_lines(void)
{
	unsigned side = ph.turned ? 1 : 0, state[2] = { 0, 0 };
	uint8_t cc, power, was_cc = ph.reg[0x1d], was_power = ph.reg[0x1e];
	bool drp = (ph.reg[0x1a] & 0x40) != 0, found = false, rd;

	if (drp) {                              /* the chip looks for a partner by itself and finds any source */
		found = phone_source() && !ph.no_rp;
		ph.reg[0x1d] = (uint8_t)((ph.reg[0x1d] & ~0x30) | (found ? 0x10 : 0x20));
	}
	rd = phone_shows_rd(side);
	/* a computer or a charger gives power once it sees the phone's Rd; a cable without a pull-up is an old charger's */
	if (phone_source() && ph.far_power && (rd || ph.no_rp)) {
		ph.vbus = true;
		ph.vbus_until = ph.ms + ph.vbus_holds;
	} else if (ph.ms >= ph.vbus_until) {
		ph.vbus = false;
	}
	for (unsigned line = 0; line < 2; line++) {
		bool shows_rd = phone_shows_rd(line);
		if (phone_source() && !ph.no_rp && (line == side || ph.far == FAR_DEBUG) && shows_rd) {
			state[line] = line == side ? ph.rp : 1;
		} else if (ph.far == FAR_STICK && line == side && !shows_rd) {
			state[line] = 2;
		}
	}
	cc = (uint8_t)((ph.reg[0x1d] & 0x30) | state[1] << 2 | state[0]);
	power = (uint8_t)((ph.reg[0x1e] & ~0x04) | (ph.vbus && (ph.reg[0x1e] & 0x08) ? 0x04 : 0));
	ph.reg[0x1d] = cc;
	ph.reg[0x1e] = power;
	if (cc != was_cc) {
		ph.reg[0x10] |= 1;
	}
	if ((power ^ was_power) & ph.reg[0x14]) {
		ph.reg[0x10] |= 2;
	}
	ph.reg[0x70] = (uint8_t)(ph.vbus ? 5000 / 25 : 0);
}

static void
phone_bc12(void)
{
	static bool had_vbus;

	if (ph.vbus && !had_vbus) {
		ph.bc_done_at = ph.ms + 600;
		ph.reg[0x87] = 0x40 | 3;                /* running, and an old result still beside it */
	} else if (!ph.vbus) {
		ph.bc_done_at = 0;
		ph.reg[0x87] = 0;
	} else if (ph.bc_done_at != 0 && ph.ms >= ph.bc_done_at) {
		ph.bc_done_at = 0;
		ph.reg[0x87] = ph.far == FAR_CHARGER || ph.bc_wrong ? 3 : ph.far == FAR_CHARGING_PORT ? 2 : 1;
	}
	had_vbus = ph.vbus;
}

/* the repeater has all it needs, and has had it for the 3 ms the stock driver gives it */
static bool
phone_repeater(void)
{
	return ph.rail33 && ph.rail12 && ph.ms - ph.powered_at >= 3;
}

/* D+ and D- reach a computer */
static bool
phone_data(void)
{
	return (ph.far == FAR_COMPUTER || ph.far == FAR_CHARGING_PORT || ph.far == FAR_DEBUG) && ph.vbus && phone_repeater() && !ph.repeater_off &&
	    ph.reg[0x93] == 0x09;
}

/* the link: stopped when told the cable is gone, started again when told it is back or when it is told nothing for 3 s;
 * a computer configures a running one in 300 ms, and one that talks to nobody for 5 s asks for the switch */
static void
phone_link_restart(void)
{
	ph.link_stopped = false;
	ph.link_restarts++;
	ph.quiet_since = ph.ms;
	ph.configured = false;
	ph.configured_at = 0;
}

static void
phone_link(void)
{
	bool data = phone_data() && !ph.link_stopped;

	if (ph.link_told != -1 && ph.link_told != ph.link_seen) {
		int was = ph.link_seen;
		ph.link_seen = ph.link_told;
		if (ph.link_told == 0 && was == 1) {
			ph.link_stopped = true;
			ph.link_stops++;
			ph.configured = false;
			ph.configured_at = 0;
			return;
		}
		if (ph.link_told == 1 && was == 0) {
			ph.quiet_restarts = 0;
			if (ph.link_stopped || !ph.configured) {
				phone_link_restart();
				return;
			}
		}
	}
	if (ph.link_stopped) {
		if (ph.ms - ph.told_at > 3000) {
			phone_link_restart();
		}
		return;
	}
	if (!data) {
		ph.configured_at = 0;           /* the state stays "configured": nobody told the link */
	} else {
		ph.quiet_since = ph.ms;
		if (!ph.configured) {
			if (ph.configured_at == 0) {
				ph.configured_at = ph.ms + 300;
			} else if (ph.ms >= ph.configured_at) {
				ph.configured = true;
				ph.sessions++;
			}
		}
	}
	if (ph.link_seen == 1 && ph.quiet_restarts < 5 && ph.ms - ph.quiet_since > 5000) {
		ph.quiet_restarts++;
		ph.no_host();
		phone_link_restart();
	}
}

/* what stands on the port controller's interrupt line, and the pad's and the GIC's say in it */
static bool
phone_irq(void)
{
	return ((ph.reg[0x10] & ph.reg[0x12]) != 0 || (ph.reg[0x11] & ph.reg[0x13]) != 0) && ph.pad_on && ph.attached && !ph.masked && !ph.lose_irqs;
}

static void
phone_ms(void)
{
	ph.ms++;
	phone_lines();
	phone_bc12();
	phone_link();
	if (phone_irq()) {
		ph.handled++;
		ph.handler(ph.ctx, 643);
	}
}

/* the port controller's registers over the bus */
static void
phone_write(uint8_t reg, const uint8_t *b, size_t n)
{
	bool ok = (n == 1 && reg == 0x93 && b[0] == 0x09) || (n == 1 && reg == 0x1a && b[0] == 0x0a) || (n == 1 && reg == 0x14 && b[0] == 0x04) ||
	    (n == 2 && reg == 0x10 && b[1] == 0 && b[0] >= 1 && b[0] <= 3) || (n == 2 && reg == 0x12 && b[1] == 0 && (b[0] == 0 || b[0] == 3));

	ph.wrong += !ok;
	/* what the port shows is never changed under a plug, and the switch never while the chip measures on the two lines */
	ph.wrong += reg == 0x1a && (ph.vbus || (ph.reg[0x1d] & 0x0f) != 0);
	ph.wrong += reg == 0x93 && ph.bc_done_at != 0;
	if (ph.writes < 64) {
		ph.written[ph.writes][0] = reg;
		ph.written[ph.writes][1] = b[0];
	}
	ph.writes++;
	for (size_t i = 0; i < n; i++) {
		if (reg == 0x10) {
			ph.reg[reg + i] &= (uint8_t)~b[i];
		} else if (!(reg == 0x93 && ph.frozen_switch)) {
			ph.reg[reg + i] = b[i];
		}
	}
}

static unsigned
phone_writes_to(uint8_t reg)
{
	unsigned n = 0;
	for (unsigned i = 0; i < ph.writes && i < 64; i++) {
		n += ph.written[i][0] == reg;
	}
	return n;
}

/* a phone as `fastboot boot` is thought to leave it: a sink on both lines, everything on, the switch closed */
static void
phone_new(void)
{
	memset(&ph, 0, sizeof(ph));
	ph.reg[0x00] = 0x6a; ph.reg[0x01] = 0x0b;
	ph.reg[0x02] = 0x79; ph.reg[0x04] = 0x02;
	ph.reg[0x12] = 0xff; ph.reg[0x13] = 0x7f;       /* the masks after a reset: everything let through */
	ph.reg[0x14] = 0xff;
	ph.reg[0x1a] = 0x0a;
	ph.reg[0x1e] = 0x08;
	ph.reg[0x93] = 0x09;
	ph.rail33 = ph.rail12 = ph.rail_known = ph.i2c_ready = true;
	ph.link_told = ph.link_seen = -1;
	ph.rp = 1;
	ph.far_power = true;
	ph.vbus_holds = 30;
}

static void
phone_plug(enum far_end far, bool turned, unsigned rp)
{
	ph.far = far;
	ph.turned = turned;
	ph.rp = rp;
}

#endif /* LGA_USBC_PHONE_H */
