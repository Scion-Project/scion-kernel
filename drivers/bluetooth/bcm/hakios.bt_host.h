/* SPDX-License-Identifier: MIT-0 */
/*
 * Between iOS's bluetoothd and a Broadcom controller that is not Apple's, the same for every phone: whole H4 packets both
 * ways, standard HCI passed through, and the few things only Apple's controllers know answered or translated. It holds no
 * lock, waits for nothing and touches no hardware: hakios.bcm_bt_kctl.c moves the bytes, and tools/bt_host_test.c runs this on
 * a computer against a simulated controller and the order of bluetoothd's start.
 *
 * The rule: the controller is asked first. Whatever it answers is what bluetoothd gets, unless it is one of these:
 *
 *   refused as unknown (status 01)      a reply that is true of the controller, where hakios.bt_host_rules.h has one
 *   LE scan commands                    Apple's vendor forms are sent as the standard commands of the family (legacy or
 *                                       extended) the controller is already in, or else can report in; a command refused
 *                                       because the controller is in the other family is said again in that one
 *   scan parameters while scanning      (refused, 0x0C) scanning off, the parameters, scanning on: one reply
 *   an advertising set's address before (refused, 0x42) kept; given to the controller when the set is made, before
 *   there is such a set                 bluetoothd hears that it is
 *
 * and two kinds of command do not reach it (hakios.bt_host_rules.h: bt_host_guard, bt_host_known_ops). No event of a link is
 * changed and no data, so nothing here can touch pairing, keys or encryption. Every reply to bluetoothd carries the opcode it
 * sent and there is one for each command.
 *
 * Use: bt_host_init() once, then bt_host_learn() and setup; bt_host_client() for each new client. Every call under one lock; none is held while bytes are sent:
 *   bt_host_from_client()       a byte from the client: what now goes to the controller
 *   bt_host_next_command()      a command of this layer's own, or one held back meanwhile, to be sent now. It gives none while
 *                               the client's own packet is half sent, so what it gives may be sent as soon as the caller
 *                               has the sending side to itself
 *   bt_host_from_controller()   a byte from the controller: what now goes to the client
 *   bt_host_next_event()        an event made here, for the client
 *   bt_host_tick()              the time, now and then: a command of this layer's own the controller never answers is given up
 */
#ifndef _HAKIOS_BT_HOST_H_
#define _HAKIOS_BT_HOST_H_

#include "hakios.bt_host_rules.h"
#include "hakios.bt_scan_cmd.h"

#define BT_HOST_OUT_MAX    260          /* the most any call gives: a whole command or event, or a byte of data */
#define BT_HOST_SLOTS      8            /* commands waiting for their reply */
#define BT_HOST_HELD       4            /* commands held back while this layer's own are out */
#define BT_HOST_EVENTS     8            /* events made here, not yet taken */
#define BT_HOST_EVENT_MAX  16
#define BT_HOST_NOTES      48           /* kinds of command something was done to: each said once */
#define BT_HOST_ADDRS      4            /* advertising sets' addresses kept */
#define BT_HOST_STEPS      3
#define BT_HOST_WAIT_MS    1000         /* for the reply to a command of this layer's own */

enum bt_host_did {
	BT_DID_REFUSED,                 /* refused by the controller, and bluetoothd told so */
	BT_DID_REPAIRED,                /* refused as unknown, answered from the rules */
	BT_DID_TRANSLATED,              /* sent as another command */
	BT_DID_GUARDED,                 /* not sent */
	BT_DID_KNOWN,                   /* not sent: answered with what the kernel had read */
	BT_DID_RESCANNED,               /* scanning off, the parameters, scanning on */
	BT_DID_KEPT_ADDR,               /* an advertising set's address kept for later */
	BT_DID_GAVE_UP,                 /* a command of this layer's own had no reply */
};

/* what was done, once for each opcode, sub-command and deed: for the console, nothing of the parameters in it */
struct bt_host_note {
	uint16_t op, sent;              /* bluetoothd's command, and the one sent for it (0: itself, or none) */
	int16_t sub;                    /* the sub-command, or -1 */
	uint8_t status;                 /* the controller's, or what bluetoothd was told */
	uint8_t did;
	const char *what;
};

struct bt_host_packet { uint16_t len; uint8_t b[BT_HOST_OUT_MAX]; };

/* one direction's framing: a command or an event is held until whole, data passes */
struct bt_host_framer { uint32_t at, total; uint8_t b[BT_HOST_OUT_MAX]; };

struct bt_host_slot { bool live; uint16_t sent, as; uint8_t n, p[255]; };

struct bt_host {
	struct bt_host_setup setup;     /* how the kernel left the controller: the caller's to fill in */
	/* the controller, as far as it is known; it outlives a client */
	uint8_t commands[64];           /* its Supported Commands */
	struct { bool has; uint8_t n, v[BT_HOST_KNOWN_MAX]; } known[BT_HOST_KNOWN];
	enum bt_family family;          /* of the first scan command it took since its reset */
	bool scanning, le_ext_reports;  /* le_ext_reports: extended advertising reports are in bluetoothd's LE event mask */
	uint8_t err_report;
	struct { uint8_t n, p[BT_SCAN_CMD_MAX]; uint16_t op; } scan_on; /* the enable that started it */
	struct { bool has; uint8_t set, a[6]; } addr[BT_HOST_ADDRS];
	uint8_t credits;                /* Num_HCI_Command_Packets, as last given */
	/* the client */
	struct bt_host_framer out, in;
	struct bt_host_slot slot[BT_HOST_SLOTS];
	struct bt_host_packet held[BT_HOST_HELD];
	unsigned held_at, held_n;
	struct { uint8_t n, b[BT_HOST_EVENT_MAX]; } event[BT_HOST_EVENTS];
	unsigned event_at, event_n;
	/* commands of this layer's own, one after another, and then the reply bluetoothd waits for */
	struct {
		bool live, sent, timed;
		uint8_t did, n, at, result;
		uint32_t since;
		struct { uint16_t op; uint8_t n, p[BT_SCAN_CMD_MAX]; } step[BT_HOST_STEPS];
		struct { uint8_t n, b[BT_HOST_EVENT_MAX]; } reply;
	} own;
	uint16_t late;                  /* one that was given up: its reply is nobody's */
	/* for the console */
	struct bt_host_note note[BT_HOST_NOTES];
	unsigned note_n, note_said;
	uint32_t sent, refused, changed, strays, lost;
	uint16_t last;                  /* the client's last command */
};

static inline void
bt_host_note(struct bt_host *h, uint8_t did, uint16_t op, int sub, uint8_t status, uint16_t sent, const char *what)
{
	h->refused += did == BT_DID_REFUSED;
	h->changed += did != BT_DID_REFUSED;
	for (unsigned i = 0; i < h->note_n; i++) {
		const struct bt_host_note *o = &h->note[i];

		if (o->op == op && o->sub == sub && o->did == did && o->status == status) {
			return;
		}
	}
	if (h->note_n < BT_HOST_NOTES) {
		h->note[h->note_n++] = (struct bt_host_note){ op, sent, (int16_t)sub, status, did, what };
	}
}

/* the next thing to say, or NULL; it stays where it is */
static inline const struct bt_host_note *
bt_host_say(struct bt_host *h)
{
	return h->note_said < h->note_n ? &h->note[h->note_said++] : NULL;
}

static inline void
bt_host_init(struct bt_host *h)
{
	memset(h, 0, sizeof(*h));
	h->credits = 1;
}

/* a new client: nothing of the last one's is waited for; what the controller was told still holds */
static inline void
bt_host_client(struct bt_host *h)
{
	h->out.at = h->out.total = h->in.at = h->in.total = 0;
	for (unsigned i = 0; i < BT_HOST_SLOTS; i++) {
		h->slot[i].live = false;
	}
	h->held_n = h->event_n = 0;
	h->own.live = false;
	h->late = 0;
	h->sent = h->refused = h->changed = h->strays = h->lost = 0;
	h->last = 0;
	h->note_n = h->note_said = 0;
}

/* the controller was reset (by the kernel, or HCI_Reset was answered) */
static inline void
bt_host_was_reset(struct bt_host *h)
{
	h->family = BT_FAMILY_NONE;
	h->scanning = h->le_ext_reports = false;
	h->err_report = 0;
	for (unsigned i = 0; i < BT_HOST_ADDRS; i++) {
		h->addr[i].has = false;
	}
}

/* what the kernel read before bluetoothd came: the return parameters after a status of 00 */
static inline void
bt_host_learn(struct bt_host *h, uint16_t op, const uint8_t *v, uint8_t n)
{
	if (op == BT_HCI_READ_COMMANDS && n >= 64) {
		memcpy(h->commands, v, 64);
	}
	for (size_t i = 0; i < BT_HOST_KNOWN; i++) {
		if (bt_host_known_ops[i] == op && n >= 1 && n <= BT_HOST_KNOWN_MAX) {
			h->known[i].has = true;
			h->known[i].n = n;
			memcpy(h->known[i].v, v, n);
		}
	}
}

/* a Command Complete: its length */
static inline size_t
bt_host_complete(uint8_t *e, uint8_t credits, uint16_t op, uint8_t status, const uint8_t *ret, size_t n)
{
	e[0] = 0x04;
	e[1] = 0x0E;
	e[2] = (uint8_t)(4 + n);
	e[3] = credits;
	e[4] = (uint8_t)op;
	e[5] = (uint8_t)(op >> 8);
	e[6] = status;
	if (n != 0) {
		memcpy(e + 7, ret, n);
	}
	return 7 + n;
}

static inline size_t
bt_host_command_out(struct bt_host *h, uint8_t *out, uint16_t op, const uint8_t *p, uint8_t n)
{
	out[0] = 0x01;
	out[1] = (uint8_t)op;
	out[2] = (uint8_t)(op >> 8);
	out[3] = n;
	memmove(out + 4, p, n);
	h->sent++;
	return 4u + n;
}

static inline void
bt_host_event_put(struct bt_host *h, const uint8_t *e, size_t n)
{
	unsigned i = (h->event_at + h->event_n) % BT_HOST_EVENTS;

	if (h->event_n == BT_HOST_EVENTS || n > BT_HOST_EVENT_MAX) {
		h->lost++;
		return;
	}
	h->event[i].n = (uint8_t)n;
	memcpy(h->event[i].b, e, n);
	h->event_n++;
}

/* the client's command answered without the controller; it may send the next, so at least one credit goes with it */
static inline void
bt_host_answer(struct bt_host *h, uint16_t op, uint8_t status, const uint8_t *ret, uint8_t n)
{
	uint8_t e[BT_HOST_EVENT_MAX];

	bt_host_event_put(h, e, bt_host_complete(e, h->credits != 0 ? h->credits : 1, op, status, ret, n));
}

/* the family a scan command of Apple's goes out in: the controller's, or one it has and bluetoothd listens to */
static inline enum bt_family
bt_host_family(const struct bt_host *h)
{
	/* Supported Commands: octet 37, bits 5 and 6, are 0x2041 and 0x2042 */
	bool ext = (h->commands[37] & 0x60) == 0x60 && h->le_ext_reports;

	return h->family != BT_FAMILY_NONE ? h->family : ext ? BT_FAMILY_EXTENDED : BT_FAMILY_LEGACY;
}

/* a whole command of the client's: what goes to the controller (0: nothing; bt_host_next_event() has the reply) */
static inline size_t
bt_host_command(struct bt_host *h, const uint8_t *c, uint8_t *out)
{
	uint16_t op = bt_scan_le16(c + 1), to = op;
	const uint8_t *p = c + 4;
	uint8_t n = c[3], q[BT_SCAN_CMD_MAX], qn = 0;
	const char *what = NULL;
	struct bt_scan_cmd scan;
	struct bt_host_slot *s = NULL;
	int status;

	h->last = op;
	status = bt_host_guard(&h->setup, op, p, n, &what);
	if (status >= 0) {
		bt_host_note(h, BT_DID_GUARDED, op, -1, (uint8_t)status, 0, what);
		bt_host_answer(h, op, (uint8_t)status, NULL, 0);
		return 0;
	}
	for (size_t i = 0; i < BT_HOST_KNOWN; i++) {
		if (bt_host_known_ops[i] == op && h->known[i].has && n == 0) {
			bt_host_note(h, BT_DID_KNOWN, op, -1, BT_ST_OK, 0, "as the kernel read it from the controller");
			bt_host_answer(h, op, BT_ST_OK, h->known[i].v, h->known[i].n);
			return 0;
		}
	}
	if ((op == BT_OP_APPLE_SCAN_PARAMS || op == BT_OP_APPLE_SCAN_ENABLE) && bt_scan_read(op, p, n, &scan)) {
		uint16_t as = bt_scan_write(&scan, bt_host_family(h), q, &qn);

		if (as != 0) {
			bt_host_note(h, BT_DID_TRANSLATED, op, -1, BT_ST_OK, as, "Apple's form of an LE scan command");
			to = as;
			p = q;
			n = qn;
		}
	}
	for (unsigned i = 0; i < BT_HOST_SLOTS && s == NULL; i++) {
		s = h->slot[i].live ? NULL : &h->slot[i];
	}
	if (s != NULL) {                        /* none free: the reply passes as the controller gives it */
		s->live = true;
		s->sent = to;
		s->as = op;
		s->n = n;
		memcpy(s->p, p, n);
	}
	return bt_host_command_out(h, out, to, p, n);
}

/* a data packet's or command's total length once byte i is in, or 0; b has the bytes up to i */
static inline uint32_t
bt_host_total(const uint8_t *b, uint32_t i)
{
	switch (b[0]) {
	case 0x01:
	case 0x03:
		return i == 3 ? 4u + b[3] : 0;
	case 0x02:
		return i == 4 ? 5u + bt_scan_le16(b + 3) : 0;
	case 0x04:
		return i == 2 ? 3u + b[2] : 0;
	default:                                /* 0x05, ISO data: 14 bits of length */
		return i == 4 ? 5u + (bt_scan_le16(b + 3) & 0x3FFFu) : 0;
	}
}

/*
 * A byte into a framer whose packets of type `whole` are held: 0 nothing yet, 1 pass the byte on, 2 f->b has a whole packet of
 * that type (bt_host_framer_done() then), -1 a byte that starts no packet this side sends.
 */
static inline int
bt_host_frame(struct bt_host_framer *f, uint8_t b, uint8_t whole)
{
	const uint32_t i = f->at;

	if (i == 0 && b != whole && b != 0x02 && b != 0x03 && b != 0x05) {
		return -1;
	}
	if (i < BT_HOST_OUT_MAX) {
		f->b[i] = b;
	}
	f->at++;
	if (f->total == 0) {
		f->total = bt_host_total(f->b, i);
	}
	if (f->b[0] == whole) {
		return f->total != 0 && f->at >= f->total ? 2 : 0;
	}
	if (f->total != 0 && f->at >= f->total) {
		f->at = f->total = 0;
	}
	return 1;
}

static inline size_t
bt_host_from_client(struct bt_host *h, uint8_t b, uint8_t *out)
{
	switch (bt_host_frame(&h->out, b, 0x01)) {
	case -1:
		h->strays++;
		return 0;
	case 0:
		return 0;
	case 1:
		out[0] = b;
		return 1;
	default:
		break;
	}
	if ((h->own.live || h->held_n != 0) && h->held_n < BT_HOST_HELD) {
		struct bt_host_packet *k = &h->held[(h->held_at + h->held_n++) % BT_HOST_HELD];

		k->len = (uint16_t)h->out.total;
		memcpy(k->b, h->out.b, k->len);
		h->out.at = h->out.total = 0;
		return 0;
	}
	h->out.at = h->out.total = 0;
	return bt_host_command(h, h->out.b, out);
}

static inline size_t
bt_host_next_command(struct bt_host *h, uint8_t *out)
{
	if (h->out.at != 0 && h->out.b[0] != 0x01) {
		return 0;                       /* the client's data is half sent (a half command has not left yet) */
	}
	if (h->own.live) {
		if (h->own.sent || h->credits == 0) {
			return 0;
		}
		h->own.sent = true;
		return bt_host_command_out(h, out, h->own.step[h->own.at].op, h->own.step[h->own.at].p, h->own.step[h->own.at].n);
	}
	while (h->held_n != 0) {
		struct bt_host_packet *k = &h->held[h->held_at];
		size_t n;

		h->held_at = (h->held_at + 1) % BT_HOST_HELD;
		h->held_n--;
		n = bt_host_command(h, k->b, out);
		if (n != 0) {
			return n;
		}
	}
	return 0;
}

static inline void
bt_host_own_step(struct bt_host *h, uint16_t op, const uint8_t *p, uint8_t n)
{
	h->own.step[h->own.n].op = op;
	h->own.step[h->own.n].n = n;
	memcpy(h->own.step[h->own.n].p, p, n);
	h->own.n++;
}

/* commands of our own to come, and the reply (a Command Complete) the client gets after them */
static inline void
bt_host_own_begin(struct bt_host *h, uint8_t did, uint16_t as, const uint8_t *ret, uint8_t n)
{
	memset(&h->own, 0, sizeof(h->own));
	h->own.live = true;
	h->own.did = did;
	h->own.reply.n = (uint8_t)bt_host_complete(h->own.reply.b, 1, as, BT_ST_OK, ret, n);
}

/* the last of them is answered, or given up: the client's reply, into out */
static inline size_t
bt_host_own_end(struct bt_host *h, uint8_t *out)
{
	h->own.live = false;
	h->own.reply.b[3] = h->credits != 0 ? h->credits : 1;
	h->own.reply.b[6] = h->own.result;
	memcpy(out, h->own.reply.b, h->own.reply.n);
	return h->own.reply.n;
}

/* what an answered command tells of the controller, whoever sent it */
static inline void
bt_host_took(struct bt_host *h, uint16_t op, const uint8_t *p, uint8_t n)
{
	struct bt_scan_cmd scan;

	if (op == BT_HCI_RESET) {
		bt_host_was_reset(h);
	} else if (op == BT_HCI_LE_EVENT_MASK && n == 8) {
		h->le_ext_reports = (p[1] & 0x10) != 0;         /* bit 12: LE Extended Advertising Report */
	} else if (op == BT_HCI_WRITE_ERR_REPORT && n == 1) {
		h->err_report = p[0];
	} else if (op == BT_HCI_ADV_SETS_CLEAR || (n >= 1 && (op == BT_HCI_ADV_SET_REMOVE || op == BT_HCI_ADV_SET_ADDR))) {
		for (unsigned i = 0; i < BT_HOST_ADDRS; i++) {
			h->addr[i].has &= op != BT_HCI_ADV_SETS_CLEAR && h->addr[i].set != p[0];
		}
	} else if (bt_scan_read(op, p, n, &scan)) {
		h->family = op == BT_OP_SCAN_PARAMS || op == BT_OP_SCAN_ENABLE ? BT_FAMILY_LEGACY : BT_FAMILY_EXTENDED;
		if (scan.enable) {
			h->scanning = scan.on;
			h->scan_on.op = op;
			h->scan_on.n = n;
			memcpy(h->scan_on.p, p, n);
		}
	}
}

/* an advertising set's address, for when there is such a set; false: no room */
static inline bool
bt_host_keep_addr(struct bt_host *h, const uint8_t *p)
{
	int at = -1;

	for (int i = BT_HOST_ADDRS - 1; i >= 0; i--) {
		if (!h->addr[i].has) {
			at = i;
		}
	}
	for (int i = 0; i < BT_HOST_ADDRS; i++) {
		if (h->addr[i].has && h->addr[i].set == p[0]) {
			at = i;
		}
	}
	if (at < 0) {
		return false;
	}
	h->addr[at].has = true;
	h->addr[at].set = p[0];
	memcpy(h->addr[at].a, p + 1, 6);
	return true;
}

/*
 * The client's command refused with `status`: true, and the client's reply is in out with its length in *len (0: it comes
 * after commands of our own), or false: the client is told what the controller said.
 */
static inline bool
bt_host_mend(struct bt_host *h, const struct bt_host_slot *s, uint8_t status, uint8_t *out, size_t *len)
{
	uint8_t ret[BT_HOST_OUT_MAX - 7], q[BT_SCAN_CMD_MAX], qn = 0;
	const char *what = NULL;
	struct bt_scan_cmd scan;

	*len = 0;
	if (status == BT_ST_UNKNOWN_COMMAND) {
		int n = bt_host_repair(s->as, s->p, s->n, h->err_report, ret, sizeof(ret) - 1, &what);

		if (n < 0) {
			return false;
		}
		bt_host_took(h, s->as, s->p, s->n);     /* what was written is read back */
		bt_host_note(h, BT_DID_REPAIRED, s->as, bt_host_sub(s->as, s->p, s->n), status, 0, what);
		*len = bt_host_complete(out, h->credits, s->as, BT_ST_OK, ret, (size_t)n);
		return true;
	}
	if (status == BT_ST_UNKNOWN_ADV_SET && s->sent == BT_HCI_ADV_SET_ADDR && s->n == 7 && bt_host_keep_addr(h, s->p)) {
		bt_host_note(h, BT_DID_KEPT_ADDR, s->as, -1, status, 0, "an advertising set's address, kept until there is the set");
		*len = bt_host_complete(out, h->credits, s->as, BT_ST_OK, NULL, 0);
		return true;
	}
	if (status != BT_ST_DISALLOWED || h->own.live || !bt_scan_read(s->sent, s->p, s->n, &scan)) {
		return false;
	}
	if (!scan.enable && h->scanning) {
		uint16_t as = bt_scan_write(&scan, h->family, q, &qn);  /* the family it scans in, whichever was used here */
		uint8_t off[BT_SCAN_CMD_MAX] = { 0 };   /* enable 0, and nothing else asked */

		if (as == 0) {
			return false;
		}
		bt_host_own_begin(h, BT_DID_RESCANNED, s->as, NULL, 0);
		bt_host_own_step(h, h->scan_on.op, off, h->scan_on.n);
		bt_host_own_step(h, as, q, qn);
		bt_host_own_step(h, h->scan_on.op, h->scan_on.p, h->scan_on.n);
		bt_host_note(h, BT_DID_RESCANNED, s->as, -1, status, 0, "new scan parameters: scanning off, then them, then on");
		return true;
	}
	{
		/* no scan that is in the way: the controller is in the other family */
		bool legacy = s->sent == BT_OP_SCAN_PARAMS || s->sent == BT_OP_SCAN_ENABLE;
		uint16_t as = bt_scan_write(&scan, legacy ? BT_FAMILY_EXTENDED : BT_FAMILY_LEGACY, q, &qn);

		if (as != 0) {
			bt_host_own_begin(h, BT_DID_TRANSLATED, s->as, NULL, 0);
			bt_host_own_step(h, as, q, qn);
			bt_host_note(h, BT_DID_TRANSLATED, s->as, -1, status, as, "the controller is in the other family of scan commands");
			return true;
		}
	}
	return false;
}

/* the reply to a command of our own */
static inline size_t
bt_host_own_reply(struct bt_host *h, uint8_t status, uint8_t *out)
{
	const uint8_t at = h->own.at;
	bool stop = status != BT_ST_OK && h->own.did == BT_DID_RESCANNED && at == 0;    /* it still scans: leave it so */

	if (status == BT_ST_OK) {
		bt_host_took(h, h->own.step[at].op, h->own.step[at].p, h->own.step[at].n);
	} else if (h->own.result == BT_ST_OK) {
		h->own.result = status;
	}
	h->own.at++;
	h->own.sent = h->own.timed = false;
	return stop || h->own.at == h->own.n ? bt_host_own_end(h, out) : 0;
}

/* a whole event: what the client gets, 0 for nothing */
static inline size_t
bt_host_event(struct bt_host *h, const uint8_t *e, size_t len, uint8_t *out)
{
	const bool complete = e[1] == 0x0E && e[2] >= 3, status_event = e[1] == 0x0F && e[2] >= 4;
	const unsigned at = complete ? 4 : 5;           /* of the opcode */
	uint8_t status;
	uint16_t op;

	memcpy(out, e, len);
	if (!complete && !status_event) {
		return len;
	}
	h->credits = e[at - 1];
	op = bt_scan_le16(e + at);
	/* a Command Complete without a status is one for no command (it only gives credits) or for one that has none */
	status = status_event ? e[3] : e[2] >= 4 ? e[6] : BT_ST_OK;
	for (unsigned i = 0; i < BT_HOST_SLOTS && op != 0; i++) {
		struct bt_host_slot *s = &h->slot[i];
		size_t n;

		if (!s->live || s->sent != op) {
			continue;
		}
		s->live = false;
		if (status != BT_ST_OK && bt_host_mend(h, s, status, out, &n)) {
			return n;
		}
		if (status == BT_ST_OK) {
			bt_host_took(h, op, s->p, s->n);
			if (op == BT_HCI_READ_COMMANDS && len == 7 + 64) {
				bt_host_learn(h, op, e + 7, 64);
			}
		} else {
			bt_host_note(h, BT_DID_REFUSED, s->as, bt_host_sub(s->as, s->p, s->n), status, s->as == op ? 0 : op, NULL);
		}
		for (unsigned k = 0; k < BT_HOST_ADDRS && status == BT_ST_OK && complete && op == BT_HCI_ADV_SET_PARAMS && s->n >= 1 &&
		    !h->own.live && len >= 7 && len - 7 <= BT_HOST_EVENT_MAX - 7; k++) {
			uint8_t q[7] = { s->p[0] };

			if (h->addr[k].has && h->addr[k].set == s->p[0]) {
				/* the set is there: its address first, then the client hears of it */
				memcpy(q + 1, h->addr[k].a, 6);
				bt_host_own_begin(h, BT_DID_KEPT_ADDR, s->as, e + 7, (uint8_t)(len - 7));
				bt_host_own_step(h, BT_HCI_ADV_SET_ADDR, q, 7);
				h->addr[k].has = false;
				return 0;
			}
		}
		out[at] = (uint8_t)s->as;
		out[at + 1] = (uint8_t)(s->as >> 8);
		return len;
	}
	if (h->own.live && h->own.sent && h->own.step[h->own.at].op == op) {
		return bt_host_own_reply(h, status, out);
	}
	if (op != 0 && op == h->late) {
		h->late = 0;
		return 0;
	}
	return len;
}

static inline size_t
bt_host_from_controller(struct bt_host *h, uint8_t b, uint8_t *out)
{
	size_t n;

	switch (bt_host_frame(&h->in, b, 0x04)) {
	case -1:
		h->strays++;
		return 0;
	case 0:
		return 0;
	case 1:
		out[0] = b;
		return 1;
	default:
		n = bt_host_event(h, h->in.b, h->in.total, out);
		h->in.at = h->in.total = 0;
		return n;
	}
}

static inline size_t
bt_host_next_event(struct bt_host *h, uint8_t *out)
{
	size_t n;

	if (h->event_n == 0 || (h->in.at != 0 && h->in.b[0] != 0x04)) {
		return 0;                       /* the controller's data is half given */
	}
	n = h->event[h->event_at].n;
	memcpy(out, h->event[h->event_at].b, n);
	h->event_at = (h->event_at + 1) % BT_HOST_EVENTS;
	h->event_n--;
	return n;
}

static inline void
bt_host_tick(struct bt_host *h, uint32_t now_ms)
{
	uint8_t e[BT_HOST_EVENT_MAX];

	if (!h->own.live) {
		return;
	}
	if (!h->own.timed) {
		h->own.timed = true;
		h->own.since = now_ms;
		return;
	}
	if (now_ms - h->own.since < BT_HOST_WAIT_MS) {
		return;
	}
	h->late = h->own.sent ? h->own.step[h->own.at].op : 0;
	h->own.result = BT_ST_DISALLOWED;
	bt_host_note(h, BT_DID_GAVE_UP, bt_scan_le16(h->own.reply.b + 4), -1, BT_ST_DISALLOWED, h->own.step[h->own.at].op,
	    "no reply to a command of the kernel's own");
	bt_host_event_put(h, e, bt_host_own_end(h, e));
}

/* the client's oldest command without a reply yet, or 0 */
static inline uint16_t
bt_host_waiting(const struct bt_host *h)
{
	for (unsigned i = 0; i < BT_HOST_SLOTS; i++) {
		if (h->slot[i].live) {
			return h->slot[i].as;
		}
	}
	return h->own.live ? bt_scan_le16(h->own.reply.b + 4) : 0;
}

#endif /* _HAKIOS_BT_HOST_H_ */
