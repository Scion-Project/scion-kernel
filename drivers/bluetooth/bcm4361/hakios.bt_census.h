/* SPDX-License-Identifier: MIT-0 */
/*
 * bt_census=N: a count-only census of what passes between iOS's bluetoothd and the Galaxy S9's BCM4361 on the kernel
 * control com.apple.uart.bluetooth (drivers/bluetooth/bcm4361/hakios.bcm4361_bt.c, bt=7), said on the console every N
 * seconds while something changed. Plain C with no kernel headers (a codec, tools/arch-layers.conf), checked on a
 * computer by tools/bt_census_test.c (tools/bt-census-test.sh).
 *
 * Why. On iOS 27 Settings > Bluetooth says "discoverable" and spins with no device listed, and nothing on record says
 * where that stops: whether bluetoothd starts an inquiry or an LE scan at all, whether the chip takes them, whether any
 * result comes back, and later, how far a pairing gets (link key request, IO capabilities, Simple Pairing Complete, SMP,
 * encryption). bt_trace= answers some of that but prints packets: two bytes of every neighbour's address and the first
 * bytes of what it advertises. This says only counts.
 *
 * What is kept, and what is never kept. Per direction, one H4 reader (the same framing as bt_trace's) that sees each
 * packet whole; from each packet only:
 *   - commands to the chip: how many of each of the opcodes of bt_census_cmds[] (discovery, connection, pairing, LE
 *     scan and connection), the first parameter byte of the two whose value matters (Write Scan Enable's scan bits,
 *     LE Set Scan Enable's enable), and per opcode how many replies (Command Complete or Status) said 00 and how many
 *     not, with the last status that was not 00;
 *   - events from the chip: how many of each of bt_census_evts[] and, for those that carry one, the last status or
 *     reason that was not 00;
 *   - discovery results (Inquiry Result 02, 22, 2F; LE Advertising Report 3E/02, Extended 3E/0D, Directed 3E/0B): how
 *     many reports (as each event numbers them), and for each report within the first BT_CENSUS_KEEP bytes of its
 *     event an RSSI bucket (bt_census_rssi_bucket()) and one bit of a 256-bit map, picked by an 8-bit hash of the
 *     reporting address (bt_census_hash()): the number of bits set is roughly how many different addresses were heard,
 *     while there are few (LE devices that rotate their address count again each time). No address, name, class of
 *     device or advertising byte is stored or said;
 *   - SMP (L2CAP channel 6 on LE, 7 on BR/EDR) on ACL data both ways: how many of each SMP code (01 Pairing Request to 0E),
 *     and the last Pairing Failed reason each way. No key, confirm value or random is looked at beyond its code byte.
 *     ACL packets are counted, not read further;
 *   - bytes that are not an H4 packet (the framing lost): counted.
 * Nothing here changes a byte: the census reads copies.
 *
 * Nothing here has been run on a phone (written 12 December 2026 from the HCI and Core specifications' event and command
 * layouts; bluetoothd's own opcodes are those of the 24B156 trace lines on phone 1's console).
 */
#ifndef _HAKIOS_BT_CENSUS_H_
#define _HAKIOS_BT_CENSUS_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define BT_CENSUS_KEEP     64      /* payload bytes a reader keeps of a packet: enough for every field read below */
#define BT_CENSUS_RSSI_N   7       /* >= -50, -51..-60, -61..-70, -71..-80, -81..-90, below -90, not given (127) */
#define BT_CENSUS_LINE_MAX 2048    /* room for any line of bt_census_line() with counts below 10^7 (tools/bt_census_test.c) */

struct bt_census_cmd {
	uint16_t opcode;
	bool keep_p0;              /* its first parameter byte is kept (the last one sent) */
	const char *name;
};

/* the commands counted (sent, answered 00, answered otherwise) */
static const struct bt_census_cmd bt_census_cmds[] = {
	{ 0x0401, false, "inquiry" },
	{ 0x0402, false, "inquiry-cancel" },
	{ 0x0405, false, "create-conn" },
	{ 0x0409, false, "accept-conn" },
	{ 0x040A, false, "reject-conn" },
	{ 0x040B, false, "link-key-reply" },
	{ 0x040C, false, "link-key-neg" },
	{ 0x0411, false, "auth" },
	{ 0x0413, false, "set-enc" },
	{ 0x0419, false, "remote-name" },
	{ 0x042B, false, "iocap-reply" },
	{ 0x042C, false, "confirm-reply" },
	{ 0x042D, false, "confirm-neg" },
	{ 0x0434, false, "iocap-neg" },
	{ 0x0C1A, true,  "scan-enable" },
	{ 0x0C45, true,  "inquiry-mode" },
	{ 0x0C56, true,  "ssp-mode" },
	{ 0x200B, false, "le-scan-params" },
	{ 0x200C, true,  "le-scan-enable" },
	{ 0x2041, false, "le-ext-scan-params" },
	{ 0x2042, true,  "le-ext-scan-enable" },
	{ 0x200D, false, "le-create-conn" },
	{ 0x2043, false, "le-ext-create-conn" },
	{ 0x2019, false, "le-start-enc" },
	{ 0x201A, false, "le-ltk-reply" },
	{ 0x201B, false, "le-ltk-neg" },
	{ 0x200A, true,  "le-adv-enable" },
	{ 0x2039, true,  "le-ext-adv-enable" },
};
#define BT_CENSUS_CMD_N (sizeof(bt_census_cmds) / sizeof(bt_census_cmds[0]))

struct bt_census_evt {
	uint16_t code;             /* the event code; 0x3Exx: LE Meta's subevent xx */
	int8_t status_at;          /* where its status or reason is in the payload, or -1 */
	const char *name;
};

/* the events counted; discovery results are counted on their own as well (reports, RSSI) */
static const struct bt_census_evt bt_census_evts[] = {
	{ 0x0001, 0,  "inquiry-complete" },
	{ 0x0002, -1, "inquiry-result" },
	{ 0x0022, -1, "inquiry-result-rssi" },
	{ 0x002F, -1, "ext-inquiry-result" },
	{ 0x0003, 0,  "conn-complete" },
	{ 0x0004, -1, "conn-request" },
	{ 0x0005, 3,  "disconnect(reason)" },
	{ 0x0006, 0,  "auth-complete" },
	{ 0x0007, 0,  "remote-name" },
	{ 0x0008, 0,  "enc-change" },
	{ 0x0030, 0,  "enc-key-refresh" },
	{ 0x0016, -1, "pin-request" },
	{ 0x0017, -1, "link-key-request" },
	{ 0x0018, -1, "link-key-notification" },
	{ 0x0031, -1, "iocap-request" },
	{ 0x0032, -1, "iocap-response" },
	{ 0x0033, -1, "confirm-request" },
	{ 0x0034, -1, "passkey-request" },
	{ 0x0036, 0,  "ssp-complete" },
	{ 0x0010, 0,  "hardware-error(code)" },
	{ 0x001A, -1, "buffer-overflow" },
	{ 0x3E01, 1,  "le-conn-complete" },
	{ 0x3E0A, 1,  "le-enh-conn-complete" },
	{ 0x3E02, -1, "le-adv-report" },
	{ 0x3E0D, -1, "le-ext-adv-report" },
	{ 0x3E0B, -1, "le-direct-adv-report" },
	{ 0x3E05, -1, "le-ltk-request" },
};
#define BT_CENSUS_EVT_N (sizeof(bt_census_evts) / sizeof(bt_census_evts[0]))

/* one direction's H4 framing (as bt_trace's): the type, the header, the payload's first BT_CENSUS_KEEP bytes */
struct bt_census_rd {
	uint8_t type;              /* 0: waiting for a type byte */
	uint8_t hlen, hneed;
	uint8_t hdr[4];
	uint32_t plen, pgot;
	uint8_t keep[BT_CENSUS_KEEP];
	bool in_junk;
};

struct bt_census {
	struct bt_census_rd to_chip, from_chip;
	uint32_t cmd_sent[BT_CENSUS_CMD_N], cmd_ok[BT_CENSUS_CMD_N], cmd_bad[BT_CENSUS_CMD_N];
	uint8_t cmd_last_bad[BT_CENSUS_CMD_N], cmd_p0[BT_CENSUS_CMD_N];
	uint32_t evt[BT_CENSUS_EVT_N], evt_bad[BT_CENSUS_EVT_N];
	uint8_t evt_last_bad[BT_CENSUS_EVT_N];
	uint32_t inquiry_reports, le_reports, le_ext_reports, le_direct_reports;
	uint32_t rssi[BT_CENSUS_RSSI_N];
	uint8_t heard[32];         /* 256 bits: bt_census_hash() of each reporting address */
	uint32_t smp_to_chip[16], smp_from_chip[16];
	uint8_t smp_fail_to_chip, smp_fail_from_chip;
	uint32_t acl_to_chip, acl_from_chip, junk_to_chip, junk_from_chip;
	uint32_t changes;          /* bumped by everything counted: the caller says a summary when it moved */
};

static inline void
bt_census_reset(struct bt_census *c)
{
	memset(c, 0, sizeof(*c));
}

/* a fresh client: the framing starts again, the counts stay */
static inline void
bt_census_restart(struct bt_census *c)
{
	memset(&c->to_chip, 0, sizeof(c->to_chip));
	memset(&c->from_chip, 0, sizeof(c->from_chip));
}

static inline unsigned
bt_census_rssi_bucket(int8_t rssi)
{
	if (rssi == 127) {
		return 6;                       /* "not available" */
	}
	if (rssi >= -50) {
		return 0;
	}
	if (rssi < -90) {
		return 5;
	}
	return (unsigned)((-51 - rssi) / 10 + 1);   /* -51..-60: 1 ... -81..-90: 4 */
}

/* 8 bits of FNV-1a over the address type and the six address bytes: a bit of a 256-bit map, not an identifier */
static inline uint8_t
bt_census_hash(uint8_t addr_type, const uint8_t *addr)
{
	uint32_t h = 2166136261u;

	h = (h ^ addr_type) * 16777619u;
	for (unsigned i = 0; i < 6; i++) {
		h = (h ^ addr[i]) * 16777619u;
	}
	return (uint8_t)(h ^ h >> 8 ^ h >> 16 ^ h >> 24);
}

static inline void
bt_census_heard(struct bt_census *c, uint8_t addr_type, const uint8_t *addr, int8_t rssi)
{
	uint8_t b = bt_census_hash(addr_type, addr);

	c->heard[b >> 3] |= (uint8_t)(1u << (b & 7));
	c->rssi[bt_census_rssi_bucket(rssi)]++;
}

static inline unsigned
bt_census_distinct(const struct bt_census *c)
{
	unsigned n = 0;

	for (unsigned i = 0; i < sizeof(c->heard); i++) {
		for (uint8_t v = c->heard[i]; v != 0; v &= (uint8_t)(v - 1)) {
			n++;
		}
	}
	return n;
}

static inline int
bt_census_cmd_index(uint16_t opcode)
{
	for (unsigned i = 0; i < BT_CENSUS_CMD_N; i++) {
		if (bt_census_cmds[i].opcode == opcode) {
			return (int)i;
		}
	}
	return -1;
}

static inline int
bt_census_evt_index(uint16_t code)
{
	for (unsigned i = 0; i < BT_CENSUS_EVT_N; i++) {
		if (bt_census_evts[i].code == code) {
			return (int)i;
		}
	}
	return -1;
}

/* a reply (Command Complete or Status) to one of the counted commands */
static inline void
bt_census_reply(struct bt_census *c, uint16_t opcode, uint8_t status)
{
	int i = bt_census_cmd_index(opcode);

	if (i < 0) {
		return;
	}
	if (status == 0) {
		c->cmd_ok[i]++;
	} else {
		c->cmd_bad[i]++;
		c->cmd_last_bad[i] = status;
	}
	c->changes++;
}

/*
 * The discovery results of an event (p, n: the payload's first bytes kept). Every report is counted (the event's own
 * Num_Responses or Num_Reports); the RSSI and the address bit only of those wholly within the bytes kept.
 */
static inline void
bt_census_results(struct bt_census *c, uint8_t code, const uint8_t *p, uint32_t n)
{
	if (n < 1) {
		return;
	}
	c->inquiry_reports += code == 0x2F ? 1u : p[0];
	if (code == 0x02 || code == 0x22) {
		/* per response 14 bytes: address 6 ...; 22's RSSI is its last byte, 02 has none */
		for (unsigned i = 0; i < p[0] && 1u + 14u * (i + 1u) <= n; i++) {
			const uint8_t *r = p + 1 + 14 * i;

			bt_census_heard(c, 0, r, code == 0x22 ? (int8_t)r[13] : 127);
		}
	} else if (code == 0x2F && n >= 15) {   /* Num_Responses (1), address 6, ..., RSSI at 14, then the EIR */
		bt_census_heard(c, 0, p + 1, (int8_t)p[14]);
	}
}

static inline void
bt_census_le_results(struct bt_census *c, const uint8_t *p, uint32_t n)
{
	/* p[0] is the subevent, p[1] Num_Reports, the reports follow */
	unsigned at = 2;
	uint8_t sub;

	if (n < 2) {
		return;
	}
	sub = p[0];
	if (sub == 0x02) {
		c->le_reports += p[1];
	} else if (sub == 0x0D) {
		c->le_ext_reports += p[1];
	} else if (sub == 0x0B) {
		c->le_direct_reports += p[1];
	} else {
		return;
	}
	for (unsigned i = 0; i < p[1]; i++) {
		unsigned dlen;

		if (sub == 0x02) {                  /* type, addr type, addr 6, data length, data, RSSI */
			if (at + 10 > n || at + 10 + (dlen = p[at + 8]) > n) {
				break;
			}
			bt_census_heard(c, p[at + 1], p + at + 2, (int8_t)p[at + 9 + dlen]);
			at += 10 + dlen;
		} else if (sub == 0x0D) {           /* type 2, addr type, addr 6, phys 2, SID, tx power, RSSI at 13, ..., length at 23 */
			if (at + 24 > n) {
				break;
			}
			dlen = p[at + 23];
			bt_census_heard(c, p[at + 2], p + at + 3, (int8_t)p[at + 13]);
			at += 24 + dlen;
		} else {                            /* 0B: type, addr type, addr 6, direct addr type, direct addr 6, RSSI */
			if (at + 16 > n) {
				break;
			}
			bt_census_heard(c, p[at + 1], p + at + 2, (int8_t)p[at + 15]);
			at += 16;
		}
	}
}

/* an ACL packet's first fragment: an SMP code on channel 6 (LE) or 7 (BR/EDR) */
static inline void
bt_census_acl(struct bt_census *c, const struct bt_census_rd *r, bool to_chip)
{
	unsigned pb = (r->hdr[1] >> 4) & 3;
	uint16_t cid;
	uint8_t code;

	if (to_chip) {
		c->acl_to_chip++;
	} else {
		c->acl_from_chip++;
	}
	c->changes++;
	if ((pb != 0 && pb != 2) || r->pgot < 5) {
		return;                             /* a continuation, or too short for an L2CAP header and a code */
	}
	cid = (uint16_t)(r->keep[2] | r->keep[3] << 8);
	if (cid != 0x0006 && cid != 0x0007) {
		return;
	}
	code = r->keep[4];
	if (code == 0 || code > 15) {
		return;
	}
	if (to_chip) {
		c->smp_to_chip[code]++;
	} else {
		c->smp_from_chip[code]++;
	}
	if (code == 0x05 && r->pgot >= 6) {     /* Pairing Failed: its reason */
		if (to_chip) {
			c->smp_fail_to_chip = r->keep[5];
		} else {
			c->smp_fail_from_chip = r->keep[5];
		}
	}
}

static inline void
bt_census_event(struct bt_census *c, const struct bt_census_rd *r)
{
	uint8_t code = r->hdr[0];
	const uint8_t *p = r->keep;
	uint32_t n = r->pgot < BT_CENSUS_KEEP ? r->pgot : BT_CENSUS_KEEP;
	uint16_t key = code;
	int i;

	if (code == 0x0E && n >= 4) {           /* Command Complete: packets, opcode, status */
		bt_census_reply(c, (uint16_t)(p[1] | p[2] << 8), p[3]);
		return;
	}
	if (code == 0x0F && n >= 4) {           /* Command Status: status, packets, opcode */
		bt_census_reply(c, (uint16_t)(p[2] | p[3] << 8), p[0]);
		return;
	}
	if (code == 0x3E) {
		if (n < 1) {
			return;
		}
		key = (uint16_t)(0x3E00 | p[0]);
	}
	i = bt_census_evt_index(key);
	if (i < 0) {
		return;
	}
	c->evt[i]++;
	c->changes++;
	if (bt_census_evts[i].status_at >= 0 && (uint32_t)bt_census_evts[i].status_at < n &&
	    p[bt_census_evts[i].status_at] != 0) {
		c->evt_bad[i]++;
		c->evt_last_bad[i] = p[bt_census_evts[i].status_at];
	}
	if (code == 0x3E) {
		bt_census_le_results(c, p, n);
	} else {
		bt_census_results(c, code, p, n);
	}
}

static inline void
bt_census_command(struct bt_census *c, const struct bt_census_rd *r)
{
	int i = bt_census_cmd_index((uint16_t)(r->hdr[0] | r->hdr[1] << 8));

	if (i < 0) {
		return;
	}
	c->cmd_sent[i]++;
	if (bt_census_cmds[i].keep_p0 && r->pgot >= 1) {
		c->cmd_p0[i] = r->keep[0];
	}
	c->changes++;
}

/* one byte of one direction (to_chip: what bluetoothd's commands became on their way out; else what the chip sent) */
static inline void
bt_census_byte(struct bt_census *c, bool to_chip, uint8_t b)
{
	struct bt_census_rd *r = to_chip ? &c->to_chip : &c->from_chip;

	if (r->type == 0) {
		if (b < 1 || b > 4) {
			if (!r->in_junk) {
				r->in_junk = true;
				if (to_chip) {
					c->junk_to_chip++;
				} else {
					c->junk_from_chip++;
				}
				c->changes++;
			}
			return;
		}
		r->in_junk = false;
		r->type = b;
		r->hlen = 0;
		r->hneed = b == 1 ? 3 : b == 2 ? 4 : b == 3 ? 3 : 2;
		r->plen = 0;
		r->pgot = 0;
		return;
	}
	if (r->hlen < r->hneed) {
		r->hdr[r->hlen++] = b;
		if (r->hlen < r->hneed) {
			return;
		}
		r->plen = r->type == 1 ? r->hdr[2] : r->type == 2 ? (uint32_t)(r->hdr[2] | r->hdr[3] << 8) :
		    r->type == 3 ? r->hdr[2] : r->hdr[1];
	} else {
		if (r->pgot < BT_CENSUS_KEEP) {
			r->keep[r->pgot] = b;
		}
		r->pgot++;
	}
	if (r->hlen == r->hneed && r->pgot == r->plen) {
		if (r->type == 1) {
			bt_census_command(c, r);
		} else if (r->type == 2) {
			bt_census_acl(c, r, to_chip);
		} else if (r->type == 4 && !to_chip) {
			bt_census_event(c, r);
		}
		/* a payload can be a link key reply, an LTK reply or an SMP key: none of it outlives its packet */
		memset(r->keep, 0, sizeof(r->keep));
		r->type = 0;
	}
}

static inline void
bt_census_bytes(struct bt_census *c, bool to_chip, const uint8_t *b, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		bt_census_byte(c, to_chip, b[i]);
	}
}

/* --- the summary, as text, without the C library's printf (the kernel and a computer both run it) --- */

struct bt_census_out {
	char *s;
	size_t room, len;
};

static inline void
bt_census_puts(struct bt_census_out *o, const char *t)
{
	while (*t != 0) {
		if (o->len + 1 < o->room) {
			o->s[o->len] = *t;
		}
		o->len++;
		t++;
	}
	if (o->room != 0) {
		o->s[o->len < o->room ? o->len : o->room - 1] = 0;
	}
}

static inline void
bt_census_putu(struct bt_census_out *o, uint32_t v)
{
	char d[11];
	int i = 10;

	d[10] = 0;
	do {
		d[--i] = (char)('0' + v % 10);
		v /= 10;
	} while (v != 0);
	bt_census_puts(o, d + i);
}

static inline void
bt_census_putx(struct bt_census_out *o, uint8_t v)
{
	static const char hex[] = "0123456789abcdef";
	char d[3] = { hex[v >> 4], hex[v & 15], 0 };

	bt_census_puts(o, d);
}

/*
 * Line `which` of the summary into s (room bytes, NUL-terminated, cut if short); returns false past the last line.
 * 0: discovery; 1: commands (only those sent); 2: events (only those seen); 3: SMP, ACL and framing.
 */
static inline bool
bt_census_line(const struct bt_census *c, unsigned which, char *s, size_t room)
{
	static const char *const bucket[BT_CENSUS_RSSI_N] = { ">=-50", "-51..-60", "-61..-70", "-71..-80", "-81..-90",
		                                              "<-90", "none" };
	struct bt_census_out o = { s, room, 0 };
	bool any = false;

	if (room != 0) {
		s[0] = 0;
	}
	switch (which) {
	case 0:
		bt_census_puts(&o, "bt: census: heard: inquiry ");
		bt_census_putu(&o, c->inquiry_reports);
		bt_census_puts(&o, ", LE ");
		bt_census_putu(&o, c->le_reports);
		bt_census_puts(&o, " + extended ");
		bt_census_putu(&o, c->le_ext_reports);
		bt_census_puts(&o, " + directed ");
		bt_census_putu(&o, c->le_direct_reports);
		bt_census_puts(&o, " reports; ~");
		bt_census_putu(&o, bt_census_distinct(c));
		bt_census_puts(&o, " addresses (bits of 256); RSSI");
		for (unsigned i = 0; i < BT_CENSUS_RSSI_N; i++) {
			bt_census_puts(&o, " ");
			bt_census_puts(&o, bucket[i]);
			bt_census_puts(&o, ":");
			bt_census_putu(&o, c->rssi[i]);
		}
		return true;
	case 1:
		bt_census_puts(&o, "bt: census: commands sent/ok/failed:");
		for (unsigned i = 0; i < BT_CENSUS_CMD_N; i++) {
			if (c->cmd_sent[i] == 0 && c->cmd_ok[i] == 0 && c->cmd_bad[i] == 0) {
				continue;
			}
			any = true;
			bt_census_puts(&o, " ");
			bt_census_puts(&o, bt_census_cmds[i].name);
			bt_census_puts(&o, " ");
			bt_census_putu(&o, c->cmd_sent[i]);
			bt_census_puts(&o, "/");
			bt_census_putu(&o, c->cmd_ok[i]);
			bt_census_puts(&o, "/");
			bt_census_putu(&o, c->cmd_bad[i]);
			if (c->cmd_bad[i] != 0) {
				bt_census_puts(&o, "(last ");
				bt_census_putx(&o, c->cmd_last_bad[i]);
				bt_census_puts(&o, ")");
			}
			if (bt_census_cmds[i].keep_p0 && c->cmd_sent[i] != 0) {
				bt_census_puts(&o, "[");
				bt_census_putx(&o, c->cmd_p0[i]);
				bt_census_puts(&o, "]");
			}
		}
		if (!any) {
			bt_census_puts(&o, " none");
		}
		return true;
	case 2:
		bt_census_puts(&o, "bt: census: events:");
		for (unsigned i = 0; i < BT_CENSUS_EVT_N; i++) {
			if (c->evt[i] == 0) {
				continue;
			}
			any = true;
			bt_census_puts(&o, " ");
			bt_census_puts(&o, bt_census_evts[i].name);
			bt_census_puts(&o, " ");
			bt_census_putu(&o, c->evt[i]);
			if (c->evt_bad[i] != 0) {
				bt_census_puts(&o, "(");
				bt_census_putu(&o, c->evt_bad[i]);
				bt_census_puts(&o, " not 00, last ");
				bt_census_putx(&o, c->evt_last_bad[i]);
				bt_census_puts(&o, ")");
			}
		}
		if (!any) {
			bt_census_puts(&o, " none");
		}
		return true;
	case 3:
		bt_census_puts(&o, "bt: census: SMP to chip");
		for (unsigned k = 1; k < 16; k++) {
			if (c->smp_to_chip[k] != 0) {
				bt_census_puts(&o, " ");
				bt_census_putx(&o, (uint8_t)k);
				bt_census_puts(&o, ":");
				bt_census_putu(&o, c->smp_to_chip[k]);
			}
		}
		if (c->smp_to_chip[5] != 0) {
			bt_census_puts(&o, " (failed, reason ");
			bt_census_putx(&o, c->smp_fail_to_chip);
			bt_census_puts(&o, ")");
		}
		bt_census_puts(&o, "; from chip");
		for (unsigned k = 1; k < 16; k++) {
			if (c->smp_from_chip[k] != 0) {
				bt_census_puts(&o, " ");
				bt_census_putx(&o, (uint8_t)k);
				bt_census_puts(&o, ":");
				bt_census_putu(&o, c->smp_from_chip[k]);
			}
		}
		if (c->smp_from_chip[5] != 0) {
			bt_census_puts(&o, " (failed, reason ");
			bt_census_putx(&o, c->smp_fail_from_chip);
			bt_census_puts(&o, ")");
		}
		bt_census_puts(&o, "; ACL to/from chip ");
		bt_census_putu(&o, c->acl_to_chip);
		bt_census_puts(&o, "/");
		bt_census_putu(&o, c->acl_from_chip);
		bt_census_puts(&o, "; not a packet to/from chip ");
		bt_census_putu(&o, c->junk_to_chip);
		bt_census_puts(&o, "/");
		bt_census_putu(&o, c->junk_from_chip);
		return true;
	default:
		return false;
	}
}

#endif /* _HAKIOS_BT_CENSUS_H_ */
