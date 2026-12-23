/* SPDX-License-Identifier: MIT-0 */
/*
 * The LE scan commands, read and written in each of the three forms iOS's bluetoothd and a controller may use: Apple's
 * vendor commands (0xFE37 parameters, 0xFE29 enable), the legacy ones (0x200B, 0x200C) and the extended ones (0x2041,
 * 0x2042). hakios.bt_host.h uses it to say to a controller in its own form what bluetoothd said in another. Plain C with no
 * kernel headers, checked by tools/bt_host_test.c.
 *
 * Why a form matters: a controller that has taken a command of the legacy advertising and scanning group since its last
 * reset refuses those of the extended group with 0x0C (Command Disallowed), and the other way round (Bluetooth Core
 * Specification, Vol 4 Part E, 3.1.1).
 *
 * The standard layouts are the Core Specification's (Vol 4 Part E, 7.8.10, 7.8.11, 7.8.64, 7.8.65). 0xFE37's and 0xFE29's
 * are described, with where they come from, in hakios.bt_vsc.h.
 */
#ifndef _HAKIOS_BT_SCAN_CMD_H_
#define _HAKIOS_BT_SCAN_CMD_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BT_OP_SCAN_PARAMS          0x200B
#define BT_OP_SCAN_ENABLE          0x200C
#define BT_OP_EXT_SCAN_PARAMS      0x2041
#define BT_OP_EXT_SCAN_ENABLE      0x2042
#define BT_OP_APPLE_SCAN_PARAMS    0xFE37
#define BT_OP_APPLE_SCAN_ENABLE    0xFE29

#define BT_PHY_1M                  0x01
#define BT_PHY_CODED               0x04
#define BT_SCAN_CMD_MAX            13      /* the longest parameters written here: 0x2041 with two PHYs */

enum bt_family { BT_FAMILY_NONE, BT_FAMILY_LEGACY, BT_FAMILY_EXTENDED };

struct bt_scan_phy { uint8_t type; uint16_t interval, window; };

struct bt_scan_cmd {
	bool enable;                    /* an enable command; else parameters */
	/* enable */
	bool on, filter;
	uint8_t filter_kind;            /* the extended command's own value (2: the filter starts anew each period) */
	uint16_t duration, period;      /* the extended command's; 0 in the others */
	/* parameters */
	uint8_t own, policy, phys;
	struct bt_scan_phy phy[2];      /* LE 1M then LE Coded, those in phys */
};

static inline bool
bt_scan_is(uint16_t op)
{
	return op == BT_OP_SCAN_PARAMS || op == BT_OP_SCAN_ENABLE || op == BT_OP_EXT_SCAN_PARAMS || op == BT_OP_EXT_SCAN_ENABLE ||
	    op == BT_OP_APPLE_SCAN_PARAMS || op == BT_OP_APPLE_SCAN_ENABLE;
}

static inline uint16_t
bt_scan_le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

static inline bool
bt_scan_phy_read(struct bt_scan_phy *y, const uint8_t *p)
{
	y->type = p[0];
	y->interval = bt_scan_le16(p + 1);
	y->window = bt_scan_le16(p + 3);
	return y->type <= 1 && y->interval >= 4 && y->window >= 4 && y->window <= y->interval;
}

/* a scan command's parameters read; false: not one, or not understood (it is then left as it is) */
static inline bool
bt_scan_read(uint16_t op, const uint8_t *p, uint8_t n, struct bt_scan_cmd *s)
{
	const bool apple = op == BT_OP_APPLE_SCAN_PARAMS;
	unsigned at, each, count = 0;

	*s = (struct bt_scan_cmd){ 0 };
	switch (op) {
	case BT_OP_SCAN_ENABLE:
	case BT_OP_EXT_SCAN_ENABLE:
	case BT_OP_APPLE_SCAN_ENABLE:
		if (n != (op == BT_OP_SCAN_ENABLE ? 2 : op == BT_OP_EXT_SCAN_ENABLE ? 6 : 9) || p[0] > 1) {
			return false;
		}
		s->enable = true;
		s->on = p[0] != 0;
		s->filter = p[1] != 0;
		s->filter_kind = op == BT_OP_EXT_SCAN_ENABLE ? p[1] : s->filter;
		if (op == BT_OP_EXT_SCAN_ENABLE) {
			s->duration = bt_scan_le16(p + 2);
			s->period = bt_scan_le16(p + 4);
		}
		return true;
	case BT_OP_SCAN_PARAMS:
		if (n != 7 || !bt_scan_phy_read(&s->phy[0], p)) {
			return false;
		}
		s->own = p[5];
		s->policy = p[6];
		s->phys = BT_PHY_1M;
		return s->own <= 3 && s->policy <= 3;
	case BT_OP_EXT_SCAN_PARAMS:
	case BT_OP_APPLE_SCAN_PARAMS:
		at = apple ? 5 : 3;             /* 0xFE37: two bytes of Apple's after the PHYs ... */
		each = apple ? 7 : 5;           /* ... and a scan-core window after each PHY's entry */
		if (n < at || p[0] > 3 || p[1] > 3 || (p[2] & BT_PHY_1M) == 0 || (p[2] & ~(BT_PHY_1M | BT_PHY_CODED)) != 0) {
			return false;
		}
		s->own = p[0];
		s->policy = p[1];
		s->phys = p[2];
		count = (s->phys & BT_PHY_CODED) != 0 ? 2 : 1;
		if (n != at + each * count) {
			return false;
		}
		for (unsigned i = 0; i < count; i++) {
			if (!bt_scan_phy_read(&s->phy[i], p + at + each * i)) {
				return false;
			}
		}
		return true;
	default:
		return false;
	}
}

static inline void
bt_scan_phy_write(uint8_t *p, const struct bt_scan_phy *y)
{
	p[0] = y->type;
	p[1] = (uint8_t)y->interval;
	p[2] = (uint8_t)(y->interval >> 8);
	p[3] = (uint8_t)y->window;
	p[4] = (uint8_t)(y->window >> 8);
}

/*
 * The same command for a controller of `family`: its opcode, and its parameters into p (BT_SCAN_CMD_MAX) and *n. 0 when the
 * family has no such command: a legacy controller scans until told to stop and on LE 1M alone (what is asked of the Coded
 * PHY besides is left out), and takes intervals up to 0x4000 only.
 */
static inline uint16_t
bt_scan_write(const struct bt_scan_cmd *s, enum bt_family family, uint8_t *p, uint8_t *n)
{
	if (family == BT_FAMILY_LEGACY && s->enable) {
		if (s->on && s->duration != 0) {
			return 0;
		}
		p[0] = s->on;
		p[1] = s->filter;
		*n = 2;
		return BT_OP_SCAN_ENABLE;
	}
	if (family == BT_FAMILY_LEGACY) {
		if (s->phy[0].interval > 0x4000) {
			return 0;
		}
		bt_scan_phy_write(p, &s->phy[0]);
		p[5] = s->own;
		p[6] = s->policy;
		*n = 7;
		return BT_OP_SCAN_PARAMS;
	}
	if (family != BT_FAMILY_EXTENDED) {
		return 0;
	}
	if (s->enable) {
		p[0] = s->on;
		p[1] = s->filter_kind;
		p[2] = (uint8_t)s->duration;
		p[3] = (uint8_t)(s->duration >> 8);
		p[4] = (uint8_t)s->period;
		p[5] = (uint8_t)(s->period >> 8);
		*n = 6;
		return BT_OP_EXT_SCAN_ENABLE;
	}
	p[0] = s->own;
	p[1] = s->policy;
	p[2] = s->phys;
	bt_scan_phy_write(p + 3, &s->phy[0]);
	*n = 8;
	if ((s->phys & BT_PHY_CODED) != 0) {
		bt_scan_phy_write(p + 8, &s->phy[1]);
		*n = 13;
	}
	return BT_OP_EXT_SCAN_PARAMS;
}

#endif /* _HAKIOS_BT_SCAN_CMD_H_ */
