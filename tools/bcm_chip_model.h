// SPDX-License-Identifier: MIT-0
/*
 * A Broadcom Bluetooth controller on the other end of a serial port, as far as its driver has to do with it (tools/
 * bcm_link_test.c, tools/lga_bt_test.c): it reads H4 commands and answers them, takes a patch between Download Minidriver and
 * Launch_RAM, changes its rate after having answered at the old one, and has an address. Time is a number the driver's sleeps
 * move. What a real one would not forgive ends in silence here too: a record sent before the minidriver is up, a command
 * before the last one's answer, any byte at another rate than its own, anything while it starts or without power. What it
 * was wrongly asked is counted in `complaints`. Written from Broadcom's published HCI vendor commands and the Bluetooth Core
 * specification; no controller was measured.
 */
#ifndef BCM_CHIP_MODEL_H
#define BCM_CHIP_MODEL_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CHIP_FIFO       4096

struct chip {
	/* what it is like: set by the test before it is powered */
	bool knows_fc45;
	bool launch_answers;
	uint32_t most_baud;             /* 0xFC18 above this is answered, and then not followed */
	bool refuses_address;           /* 0xFC01: status 0x0c */
	bool ignores_address;           /* 0xFC01: status 0, and the old address kept */
	bool no_bd_addr;                /* 0x1009 is not answered */
	unsigned bad_record;            /* this record (1 is the first) is refused; 0: none */
	bool chatter;                   /* an event nobody asked for before every answer, a late one, and a byte that is no packet's */
	bool dead;                      /* never says anything */
	uint8_t address[6];

	/* what it is doing */
	bool powered, minidriver, patched, awake_said;
	uint64_t now;                   /* ms */
	uint64_t busy_until;            /* it hears nothing before this */
	uint64_t launch_at;
	uint32_t baud, uart;            /* its rate; the UART's */
	uint8_t in[4 + 255];
	unsigned in_n;
	uint8_t out[CHIP_FIFO];
	unsigned out_r, out_w;
	unsigned records, writes, resets, powers, inquiries;
	uint32_t sum;                   /* of the bytes of the records it took */
	unsigned complaints;
	char complaint[96];
};

static void
chip_complains(struct chip *c, const char *what)
{
	if (c->complaints++ == 0) {
		snprintf(c->complaint, sizeof(c->complaint), "%s", what);
	}
}

static void
chip_says(struct chip *c, const uint8_t *b, unsigned n)
{
	for (unsigned i = 0; i < n; i++) {
		/* heard at another rate, a byte is another byte */
		c->out[c->out_w++ % CHIP_FIFO] = c->baud == c->uart ? b[i] : (uint8_t)(0xf0 | (b[i] & 0x0f));
	}
}

static void
chip_answers(struct chip *c, uint16_t opcode, uint8_t status, const uint8_t *ret, uint8_t n)
{
	uint8_t e[3 + 4 + 255] = { 0x04, 0x0e, (uint8_t)(4 + n), 1, (uint8_t)opcode, (uint8_t)(opcode >> 8), status };

	if (n != 0) {
		memcpy(e + 7, ret, n);
	}
	if (c->chatter) {
		/* ... and one more answer to an earlier command */
		static const uint8_t other[] = { 0x99, 0x04, 0xff, 0x02, 0x55, 0xaa, 0x04, 0x0e, 0x04, 0x01, 0x05, 0x10, 0x00 };

		chip_says(c, other, sizeof(other));
	}
	chip_says(c, e, 7u + n);
}

static void
chip_starts(struct chip *c)
{
	c->baud = 115200;
	c->in_n = 0;
	c->minidriver = c->patched = false;
	c->records = c->writes = 0;
	c->sum = 0;
	c->out_r = c->out_w;
}

static void
chip_power(struct chip *c, bool on)
{
	if (on && !c->powered) {
		chip_starts(c);
		c->powers++;
		c->busy_until = c->now + 60;
	}
	c->powered = on;
}

static void
chip_scans(struct chip *c, uint16_t opcode)
{
	/* one device with a name in each kind of scan; the names and addresses are made up */
	static const uint8_t eir[] = { 0x04, 0x2f, 21, 1, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 1, 0, 0x04, 0x04, 0x24, 0, 0, 0xc4,
		5, 0x09, 'K', 'e', 'y', 's' };
	static const uint8_t over[] = { 0x04, 0x01, 1, 0 };
	static const uint8_t le[] = { 0x04, 0x3e, 18, 2, 1, 0, 1, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 6, 5, 0x09, 'B', 'a', 'n', 'd',
		0xb0 };

	if (opcode == 0x0401) {
		c->inquiries++;
		chip_says(c, eir, sizeof(eir));
		chip_says(c, over, sizeof(over));
	} else {
		chip_says(c, le, sizeof(le));
	}
}

static void
chip_does(struct chip *c)
{
	uint16_t op = (uint16_t)(c->in[1] | c->in[2] << 8);
	const uint8_t *p = c->in + 4;
	uint8_t n = c->in[3];

	if (c->out_r != c->out_w && !c->awake_said) {
		chip_complains(c, "a command before the last answer was read");
	}
	if (c->minidriver && op != 0xfc4c && op != 0xfc4e) {
		chip_complains(c, "a command that is no record while the patch is loaded");
	}
	switch (op) {
	case 0x0c03:
		c->resets++;
		chip_answers(c, op, 0, NULL, 0);
		return;
	case 0x1001: {
		/* HCI and LMP version 5.4, the revision and subversion the patch's once it runs, Broadcom */
		uint8_t v[8] = { 13, 0x00, 0x00, 13, 0x0f, 0x00, 0x00, 0x61 };

		if (c->patched) {
			v[1] = 0x23;
			v[2] = 0x01;
			v[6] = 0x19;
		}
		chip_answers(c, op, 0, v, sizeof(v));
		return;
	}
	case 0x0c14: {
		uint8_t name[248] = "BCM4383 made up";

		if (c->patched) {
			strcpy((char *)name, "BCM4383 made up, patched");
		}
		chip_answers(c, op, 0, name, sizeof(name));
		return;
	}
	case 0xfc2e:
		c->minidriver = true;
		c->records = c->writes = 0;
		c->sum = 0;
		chip_answers(c, op, 0, NULL, 0);
		c->busy_until = c->now + 50;
		return;
	case 0xfc4c:
		if (!c->minidriver) {
			chip_complains(c, "a record with no minidriver");
			chip_answers(c, op, 0x0c, NULL, 0);
			return;
		}
		c->records++;
		if (c->records == c->bad_record) {
			chip_answers(c, op, 0x12, NULL, 0);
			return;
		}
		c->writes++;
		for (unsigned i = 0; i < n; i++) {
			c->sum = c->sum * 31 + p[i];
		}
		chip_answers(c, op, 0, NULL, 0);
		return;
	case 0xfc4e:
		if (!c->minidriver) {
			chip_complains(c, "Launch_RAM with no minidriver");
		}
		if (c->launch_answers) {
			chip_answers(c, op, 0, NULL, 0);
		}
		c->minidriver = false;
		c->patched = true;
		c->launch_at = c->now;
		c->busy_until = c->now + (c->launch_answers ? 250 : 1000);
		return;
	case 0xfc45:
		chip_answers(c, op, c->knows_fc45 ? 0 : 0x01, NULL, 0);
		return;
	case 0xfc18: {
		uint32_t baud = (uint32_t)p[2] | (uint32_t)p[3] << 8 | (uint32_t)p[4] << 16 | (uint32_t)p[5] << 24;

		if (n != 6 || p[0] != 0 || p[1] != 0) {
			chip_answers(c, op, 0x12, NULL, 0);
			return;
		}
		chip_answers(c, op, 0, NULL, 0);
		c->baud = baud <= c->most_baud ? baud : c->baud;
		return;
	}
	case 0xfc01:
		if (n == 6 && !c->refuses_address && !c->ignores_address) {
			memcpy(c->address, p, 6);
		}
		chip_answers(c, op, n != 6 || c->refuses_address ? 0x0c : 0, NULL, 0);
		return;
	case 0x1009:
		if (!c->no_bd_addr) {
			chip_answers(c, op, 0, c->address, 6);
		}
		return;
	case 0x0c01:
	case 0x0c45:
	case 0x200b:
		chip_answers(c, op, 0, NULL, 0);
		return;
	case 0x200c:
		chip_answers(c, op, 0, NULL, 0);
		c->awake_said = p[0] != 0;      /* reports come unasked while it scans */
		if (p[0] != 0) {
			chip_scans(c, op);
		}
		return;
	case 0x0401: {
		static const uint8_t begun[] = { 0x04, 0x0f, 4, 0, 1, 0x01, 0x04 };

		chip_says(c, begun, sizeof(begun));
		chip_scans(c, op);
		return;
	}
	default:
		chip_answers(c, op, 0x01, NULL, 0);
		return;
	}
}

/* a byte from the UART */
static void
chip_hears(struct chip *c, uint8_t b)
{
	if (!c->powered || c->dead) {
		return;
	}
	if (c->now < c->busy_until) {
		chip_complains(c, "a byte while it starts");
		return;
	}
	if (c->baud != c->uart) {
		return;
	}
	if (c->in_n == 0 && b != 1) {
		chip_complains(c, "a byte that begins no command");
		return;
	}
	c->in[c->in_n++] = b;
	if (c->in_n >= 4 && c->in_n == 4u + c->in[3]) {
		chip_does(c);
		c->in_n = 0;
	}
}

static int
chip_byte(struct chip *c)
{
	return c->out_r == c->out_w ? -1 : c->out[c->out_r++ % CHIP_FIFO];
}

#endif /* BCM_CHIP_MODEL_H */
