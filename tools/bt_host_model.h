// SPDX-License-Identifier: MIT-0
/*
 * A Bluetooth controller as iOS's bluetoothd would find one behind hakios.bt_host.h (tools/bt_host_test.c, tools/
 * bt_kctl_test.c): Broadcom's, patched and at its rate, and not Apple's. It is as strict as the Bluetooth Core
 * Specification lets one be: it refuses the family of advertising and scan commands it was not first asked in (Vol 4 Part E,
 * 3.1.1), scan parameters while it scans, and an address for an advertising set there is not; it does not know Apple's
 * commands; and it complains, for the test to fail, about a command it should never have been sent or one sent without a
 * credit. Written from the specification and docs/ios27/BLUETOOTH.md; no controller was measured.
 */
#ifndef BT_HOST_MODEL_H
#define BT_HOST_MODEL_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CTL_OUT 8192

struct ctl {
	/* what it is like */
	bool extended;                  /* it has the extended commands */
	bool refuses_by_status;         /* a refusal is a Command Status, not a Command Complete */
	bool credit_later;              /* each reply gives no credit; the credit comes in an event of its own after it */
	bool knows_err_report;
	uint16_t mute;                  /* this command is not answered */
	uint16_t fail;                  /* ... and this one with fail_status */
	uint8_t fail_status;
	uint8_t sco[5];
	/* what it is doing */
	int family;                     /* 0 none, 1 legacy, 2 extended */
	bool scanning, params;
	uint8_t scan_type, scan_filter;
	uint16_t interval;
	uint32_t sets, addressed;       /* advertising sets made; those given an address */
	uint8_t set_addr[6];
	int credits;
	uint32_t credit_at;             /* the credit counts once the other side has read this far */
	uint8_t in[70000];
	uint32_t in_n;
	uint8_t out[CTL_OUT];
	uint32_t out_r, out_w;
	uint32_t commands, data;        /* received */
	uint16_t seen[256];             /* the last opcodes */
	unsigned complaints;
	char complaint[96];
};

static void
ctl_complains(struct ctl *c, const char *what, uint16_t op)
{
	if (c->complaints++ == 0) {
		snprintf(c->complaint, sizeof(c->complaint), "%s (%04x)", what, op);
	}
}

static void
ctl_says(struct ctl *c, const uint8_t *b, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		c->out[c->out_w++ % CTL_OUT] = b[i];
	}
}

static int
ctl_byte(struct ctl *c)
{
	return c->out_r == c->out_w ? -1 : c->out[c->out_r++ % CTL_OUT];
}

static void
ctl_answers(struct ctl *c, uint16_t op, uint8_t status, const uint8_t *ret, uint8_t n)
{
	uint8_t credit = c->credit_later ? 0 : 1;

	if (op == c->mute) {
		return;
	}
	if (status != 0 && c->refuses_by_status) {
		uint8_t e[7] = { 4, 0x0f, 4, status, credit, (uint8_t)op, (uint8_t)(op >> 8) };

		ctl_says(c, e, 7);
	} else {
		uint8_t e[7 + 255] = { 4, 0x0e, (uint8_t)(4 + n), credit, (uint8_t)op, (uint8_t)(op >> 8), status };

		if (n != 0) {
			memcpy(e + 7, ret, n);
		}
		ctl_says(c, e, 7u + n);
	}
	if (c->credit_later) {
		static const uint8_t give[6] = { 4, 0x0e, 3, 1, 0, 0 };

		ctl_says(c, give, 6);
	}
	c->credit_at = c->out_w;
	c->credits = 0;
}

/* the family an LE command belongs to: 0 neither */
static int
ctl_family(uint16_t op)
{
	return (op >= 0x2006 && op <= 0x200d) ? 1 : (op >= 0x2035 && op <= 0x2048) || op == 0x204a ? 2 : 0;
}

static void
ctl_does(struct ctl *c, uint16_t op, const uint8_t *p, uint8_t n)
{
	const uint8_t zeros[255] = { 0 };
	int family = ctl_family(op);

	c->seen[c->commands++ % 256] = op;
	if (c->credits == 0 && (int32_t)(c->out_r - c->credit_at) >= 0) {
		c->credits = 1;
	}
	if (c->credits-- <= 0) {
		ctl_complains(c, "a command without a credit", op);
	}
	if (op == 0xfc01 || op == 0xfc18 || op == 0xfc45 || op == 0xfc2e || op == 0xfc4c || op == 0xfc4e || (op == 0xfc27 && p[0] != 0)) {
		ctl_complains(c, "a command that undoes the kernel's work", op);
	}
	if (op == c->fail) {
		ctl_answers(c, op, c->fail_status, NULL, 0);
		return;
	}
	if (family == 2 && !c->extended) {
		ctl_answers(c, op, 0x01, NULL, 0);
		return;
	}
	if (family != 0 && c->family != 0 && c->family != family) {
		ctl_answers(c, op, 0x0c, NULL, 0);
		return;
	}
	c->family = family != 0 ? family : c->family;
	switch (op) {
	case 0x0c03:
		c->family = 0;
		c->scanning = c->params = false;
		c->sets = c->addressed = 0;
		ctl_answers(c, op, 0, NULL, 0);
		return;
	case 0x1002: {
		uint8_t s[64];

		memset(s, 0xff, sizeof(s));
		s[37] = c->extended ? 0xff : 0x00;
		ctl_answers(c, op, 0, s, 64);
		return;
	}
	case 0x1009:
		ctl_answers(c, op, 0, (const uint8_t *)"\x11\x12\x13\x14\x15\x16", 6);
		return;
	case 0x2007:
		ctl_answers(c, op, 0, (const uint8_t *)"\x08", 1);
		return;
	case 0x204a:
		ctl_answers(c, op, 0, (const uint8_t *)"\x05", 1);
		return;
	case 0x203a:
		ctl_answers(c, op, 0, (const uint8_t *)"\x72\x06", 2);
		return;
	case 0x203b:
		ctl_answers(c, op, 0, (const uint8_t *)"\x04", 1);
		return;
	case 0x200b:
	case 0x2041:
		if (c->scanning) {
			ctl_answers(c, op, 0x0c, NULL, 0);
			return;
		}
		if (n != (op == 0x200b ? 7 : p[2] == 5 ? 13 : 8)) {
			ctl_answers(c, op, 0x12, NULL, 0);
			return;
		}
		p += op == 0x200b ? 0 : 3;
		c->params = true;
		c->scan_type = p[0];
		c->interval = (uint16_t)(p[1] | p[2] << 8);
		ctl_answers(c, op, 0, NULL, 0);
		return;
	case 0x200c:
	case 0x2042:
		if (n != (op == 0x200c ? 2 : 6)) {
			ctl_answers(c, op, 0x12, NULL, 0);
			return;
		}
		c->scanning = p[0] != 0;
		c->scan_filter = p[1];
		ctl_answers(c, op, 0, NULL, 0);
		return;
	case 0x2035:
		if ((c->sets >> p[0] & 1) == 0) {
			ctl_answers(c, op, 0x42, NULL, 0);
			return;
		}
		c->addressed |= 1u << p[0];
		memcpy(c->set_addr, p + 1, 6);
		ctl_answers(c, op, 0, NULL, 0);
		return;
	case 0x2036:
		c->sets |= 1u << p[0];
		ctl_answers(c, op, 0, (const uint8_t *)"\x07", 1);
		return;
	case 0x203c:
		c->sets &= ~(1u << p[0]);
		ctl_answers(c, op, 0, NULL, 0);
		return;
	case 0x203d:
		c->sets = 0;
		ctl_answers(c, op, 0, NULL, 0);
		return;
	case 0x0c5a:
	case 0x0c5b:
		ctl_answers(c, op, c->knows_err_report ? 0 : 0x01, (const uint8_t *)"\x01", c->knows_err_report && op == 0x0c5a);
		return;
	case 0xfc1c:
		memcpy(c->sco, p, 5);
		ctl_answers(c, op, 0, NULL, 0);
		return;
	case 0xfc1d:
		ctl_answers(c, op, 0, c->sco, 5);
		return;
	case 0x0405: {                  /* Create Connection: only a Command Status */
		const uint8_t e[7] = { 4, 0x0f, 4, 0, 1, 0x05, 0x04 };

		ctl_says(c, e, 7);
		c->credit_at = c->out_w;
		return;
	}
	default:
		if (op >> 10 == 0x3f) {
			ctl_answers(c, op, 0x01, NULL, 0);
		} else {
			ctl_answers(c, op, 0, zeros, 8);
		}
		return;
	}
}

static void
ctl_hears(struct ctl *c, uint8_t b)
{
	uint32_t total = 0;

	if (c->in_n == 0 && (b < 1 || b > 5 || b == 4)) {
		ctl_complains(c, "a byte that begins no packet", b);
		return;
	}
	c->in[c->in_n++] = b;
	if (c->in[0] == 1 || c->in[0] == 3) {
		total = c->in_n >= 4 ? 4u + c->in[3] : 0;
	} else if (c->in_n >= 5) {
		total = 5u + ((c->in[3] | (uint32_t)c->in[4] << 8) & (c->in[0] == 5 ? 0x3fff : 0xffff));
	}
	if (total == 0 || c->in_n < total) {
		return;
	}
	c->in_n = 0;
	if (c->in[0] == 1) {
		ctl_does(c, (uint16_t)(c->in[1] | c->in[2] << 8), c->in + 4, c->in[3]);
	} else {
		c->data++;
		ctl_says(c, c->in, total);      /* it says data back, so that the test sees it whole */
	}
}

/* how often it was sent op, of its last 256 commands */
static unsigned
ctl_saw(const struct ctl *c, uint16_t op)
{
	unsigned n = 0;

	for (uint32_t i = 0; i < c->commands && i < 256; i++) {
		n += c->seen[i] == op;
	}
	return n;
}

#endif /* BT_HOST_MODEL_H */
