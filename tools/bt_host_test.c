// SPDX-License-Identifier: MIT-0
/*
 * drivers/bluetooth/bcm/hakios.bt_host.h (with hakios.bt_host_rules.h and hakios.bt_scan_cmd.h) between a made-up controller
 * (tools/bt_host_model.h) and the order in which iOS's bluetoothd starts. The order and the lengths its parsers want are
 * written here from docs/pixel10-bluetooth.md's table, which says where each is from; nothing in it is a recording.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../drivers/bluetooth/bcm/hakios.bt_host.h"
#include "bt_host_model.h"

static struct bt_host h;
static struct ctl c;
static uint8_t got[16384];
static size_t got_n;
static uint32_t now;
static unsigned chunk = 1;              /* bytes of the controller's given at once before the other side has a turn */

static const uint8_t own[6] = { 0x11, 0x12, 0x13, 0x14, 0x15, 0x16 };

#define CHECK(x) do { if (!(x)) { printf("bt_host_test: line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static void
to_controller(const uint8_t *b, size_t n)
{
	CHECK(n <= BT_HOST_OUT_MAX);
	for (size_t i = 0; i < n; i++) {
		ctl_hears(&c, b[i]);
	}
	if (c.complaints != 0) {
		printf("bt_host_test: the controller: %s\n", c.complaint);
		exit(1);
	}
}

static void
to_client(const uint8_t *b, size_t n)
{
	CHECK(n <= BT_HOST_OUT_MAX && got_n + n <= sizeof(got));
	memcpy(got + got_n, b, n);
	got_n += n;
}

static void
own_commands(void)
{
	uint8_t out[BT_HOST_OUT_MAX];
	size_t n;

	while ((n = bt_host_next_command(&h, out)) != 0) {
		to_controller(out, n);
	}
}

static void
write_bytes(const uint8_t *b, size_t n)
{
	uint8_t out[BT_HOST_OUT_MAX];

	for (size_t i = 0; i < n; i++) {
		to_controller(out, bt_host_from_client(&h, b[i], out));
		own_commands();
	}
}

/* until nothing moves */
static void
settle(void)
{
	uint8_t out[BT_HOST_OUT_MAX];
	bool moved = true;

	while (moved) {
		moved = false;
		for (unsigned i = 0; i < chunk; i++) {
			int b = ctl_byte(&c);
			size_t n;

			if (b >= 0) {
				to_client(out, bt_host_from_controller(&h, (uint8_t)b, out));
				moved = true;
			}
			while ((n = bt_host_next_event(&h, out)) != 0) {
				to_client(out, n);
				moved = true;
			}
		}
		own_commands();
	}
}

/* a command, and its one reply: the status; ret and len are what follows it */
static uint8_t ret[255];
static size_t ret_n;

static void
send(uint16_t op, const uint8_t *p, uint8_t n)
{
	uint8_t k[4 + 255] = { 1, (uint8_t)op, (uint8_t)(op >> 8), n };

	if (n != 0) {
		memcpy(k + 4, p, n);
	}
	write_bytes(k, 4u + n);
}

static uint8_t
reply(uint16_t op)
{
	size_t at = 0;
	int found = 0, status = 0;

	settle();
	while (at < got_n) {
		const uint8_t *e = got + at;
		unsigned where = e[1] == 0x0e ? 4 : 5;

		CHECK(e[0] == 4 && at + 3u + e[2] <= got_n);
		at += 3u + e[2];
		if ((e[1] == 0x0e || e[1] == 0x0f) && (e[where] | e[where + 1] << 8) != 0) {
			CHECK((e[where] | e[where + 1] << 8) == op);
			found++;
			CHECK(e[where - 1] != 0 || c.credit_later);
			status = e[1] == 0x0e ? e[6] : e[3];
			ret_n = e[1] == 0x0e ? e[2] - 4u : 0;
			memcpy(ret, e + 7, ret_n);
		}
	}
	got_n = 0;
	CHECK(found == 1);
	return (uint8_t)status;
}

static uint8_t
ask(uint16_t op, const char *p, uint8_t n)
{
	send(op, (const uint8_t *)p, n);
	return reply(op);
}

static bool
noted(uint8_t did, uint16_t op)
{
	for (unsigned i = 0; i < h.note_n; i++) {
		if (h.note[i].did == did && h.note[i].op == op) {
			return true;
		}
	}
	return false;
}

/* as the kernel leaves the controller, and a client connected */
static void
begin(bool extended)
{
	uint8_t all[64];

	memset(&c, 0, sizeof(c));
	c.extended = extended;
	c.credits = 1;
	got_n = 0;
	bt_host_init(&h);
	memset(all, 0xff, sizeof(all));
	all[37] = extended ? 0x60 : 0;
	bt_host_learn(&h, 0x1002, all, 64);
	bt_host_learn(&h, 0x2007, (const uint8_t *)"\x08", 1);
	if (extended) {
		bt_host_learn(&h, 0x203a, (const uint8_t *)"\x72\x06", 2);
		bt_host_learn(&h, 0x203b, (const uint8_t *)"\x04", 1);
		bt_host_learn(&h, 0x204a, (const uint8_t *)"\x05", 1);
	}
	h.setup.baud = 4000000;
	memcpy(h.setup.addr, own, 6);
	bt_host_client(&h);
}

#define MASK_EXT  "\xff\xff\x0f\0\0\0\0\0"
#define MASK_OLD  "\x1f\0\0\0\0\0\0\0"
/* own address random, any advertiser, LE 1M; Apple's 2 and 1; active, 0x40, 0x30, scan core 0x1e */
#define FE37      "\x01\x00\x01\x02\x01\x01\x40\x00\x30\x00\x1e\x00"
#define FE29_ON   "\x01\x01\0\0\0\0\0\0\0"
#define FE29_OFF  "\0\0\0\0\0\0\0\0\0"
#define P2041     "\x01\x00\x01\x00\xe0\x01\x2b\x00"

/* bluetoothd's start, as far as it is known: each reply as its parsers want it */
static void
start(void)
{
	CHECK(ask(0x0c03, NULL, 0) == 0);
	CHECK(ask(0x1001, NULL, 0) == 0);
	CHECK(ask(0x1009, NULL, 0) == 0 && ret_n == 6 && memcmp(ret, own, 6) == 0);
	CHECK(ask(0x1002, NULL, 0) == 0 && ret_n == 64);
	CHECK(ask(0xfdda, NULL, 0) == 0 && ret_n >= 4);         /* aborts on fewer */
	CHECK(ask(0xfdfd, "\0", 1) == 0);
	CHECK(ask(0xfdfd, "\x01", 1) == 0x01);                  /* it goes on after this one */
	CHECK(ask(0xfff2, "\x01\x14\x00\x01", 4) == 0x01);
	CHECK(ask(0xfce2, "\x0d", 1) == 0 && ret_n >= 8);
	CHECK(ask(0xfce2, "\x15", 1) == 0x01);
	CHECK(ask(0x2007, NULL, 0) == 0 && ret_n == 1 && ret[0] == 8);     /* restarts when refused */
	CHECK(ask(0x204a, NULL, 0) == (c.extended ? 0 : 1));
	CHECK(ask(0x0c5a, NULL, 0) == 0 && ret_n == 1 && ret[0] == 0);
	CHECK(ask(0x0c5b, "\x01", 1) == 0);
	CHECK(ask(0x0c5a, NULL, 0) == 0 && ret_n == 1 && ret[0] == 1);
	CHECK(ask(0xfe3b, "\x01", 1) == 0 && ret_n >= 212);     /* aborts on fewer */
	CHECK(ask(0xfe2c, "\x03\x01", 2) == 0x01);
}

static void
test_start(void)
{
	for (int kind = 0; kind < 16; kind++) {
		begin(kind & 1);
		c.refuses_by_status = kind & 2;
		c.credit_later = kind & 4;
		chunk = kind & 8 ? 40 : 1;
		start();
		CHECK(c.family == 0 && h.family == BT_FAMILY_NONE);     /* free to scan in either way */
		CHECK(ctl_saw(&c, 0x2007) == 0 && (ctl_saw(&c, 0x204a) == 0 || !c.extended));

		/* Apple's scan, in the family bluetoothd listens for */
		CHECK(ask(0x2001, kind & 1 ? MASK_EXT : MASK_OLD, 8) == 0);
		CHECK(ask(0xfe37, FE37, 12) == 0 && c.params && c.scan_type == 1 && c.interval == 0x40);
		CHECK(ask(0xfe29, FE29_ON, 9) == 0 && c.scanning && c.scan_filter == 1);
		CHECK(c.family == (kind & 1 ? 2 : 1));
		CHECK(noted(BT_DID_TRANSLATED, 0xfe37) && noted(BT_DID_REFUSED, 0xfe2c) && !noted(BT_DID_REFUSED, 0xfdda));

		/* other parameters while it scans: off, them, on, and one reply */
		CHECK(ask(0xfe37, "\x01\x00\x01\x02\x02\x00\xe0\x01\x2b\x00\x1e\x00", 12) == 0);
		CHECK(c.scanning && c.scan_type == 0 && c.interval == 0x1e0 && c.scan_filter == 1);
		CHECK(noted(BT_DID_RESCANNED, 0xfe37));
		CHECK(ask(0xfe29, FE29_OFF, 9) == 0 && !c.scanning);

		/* and again after a reset */
		CHECK(ask(0x0c03, NULL, 0) == 0 && h.family == BT_FAMILY_NONE && !h.le_ext_reports);
		CHECK(ask(0x0c5a, NULL, 0) == 0 && ret[0] == 0);
		CHECK(ask(0xfe37, FE37, 12) == 0 && c.family == 1);     /* the mask is the default one again */
	}
	chunk = 1;
}

static void
test_families(void)
{
	/* what ios-hyper saw: standard extended parameters, Apple's enable. The older table sent 0x200C, refused */
	begin(true);
	CHECK(ask(0x2041, P2041, 8) == 0 && c.family == 2);
	CHECK(ask(0xfe29, FE29_ON, 9) == 0 && c.scanning && ctl_saw(&c, 0x2042) == 1 && ctl_saw(&c, 0x200c) == 0);

	/* the controller in the legacy family (it advertises): the extended command said again as the legacy one */
	begin(true);
	CHECK(ask(0x2006, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 15) == 0 && c.family == 1);
	CHECK(ask(0x2041, P2041, 8) == 0 && c.params && c.interval == 0x1e0 && ctl_saw(&c, 0x200b) == 1);
	CHECK(ask(0x2042, "\x01\x01\0\0\0\0", 6) == 0 && c.scanning && ctl_saw(&c, 0x200c) == 1);
	CHECK(h.scanning && h.scan_on.op == 0x200c);
	/* new parameters in the other form while it scans */
	CHECK(ask(0x2041, "\x01\x00\x01\x00\x60\x00\x30\x00", 8) == 0 && c.scanning && c.interval == 0x60 && ctl_saw(&c, 0x2041) == 2);
	/* a scan that ends by itself is not a legacy one */
	CHECK(ask(0x2042, "\0\0\0\0\0\0", 6) == 0);
	CHECK(ask(0x2042, "\x01\0\x10\0\0\0", 6) == 0x0c && !c.scanning);

	/* ... and the other way round */
	begin(true);
	CHECK(ask(0x2036, "\x01", 1) == 0 && c.family == 2);
	CHECK(ask(0x200b, "\x01\x40\x00\x30\x00\x01\x00", 7) == 0 && c.scan_type == 1 && ctl_saw(&c, 0x2041) == 1);

	/* extended reports are bit 12 of the mask, and no other */
	begin(true);
	CHECK(ask(0x2001, "\xff\xef\x0f\0\0\0\0\0", 8) == 0 && ask(0xfe37, FE37, 12) == 0 && c.family == 1);

	/* two PHYs */
	begin(true);
	CHECK(ask(0x2001, MASK_EXT, 8) == 0);
	CHECK(ask(0xfe37, "\x01\x00\x05\x02\x01\x01\x40\x00\x30\x00\x1e\x00\x00\x80\x00\x20\x00\x1e\x00", 19) == 0);
	CHECK(c.scan_type == 1 && c.interval == 0x40);

	/* a shape that is not known goes as it is, and is refused */
	CHECK(ask(0xfe37, FE37, 11) == 0x01 && ask(0xfe29, "\x02\0\0\0\0\0\0\0\0", 9) == 0x01);
	/* a controller that refuses the parameters for another reason says so */
	c.fail = 0x2041;
	c.fail_status = 0x12;
	CHECK(ask(0xfe37, FE37, 12) == 0x12);
	c.refuses_by_status = true;
	CHECK(ask(0xfe37, FE37, 12) == 0x12 && noted(BT_DID_REFUSED, 0xfe37));
}

static void
test_rescan_failures(void)
{
	/* the parameters fail in the middle: scanning goes on, with the old ones, and bluetoothd hears of it */
	begin(false);
	CHECK(ask(0xfe37, FE37, 12) == 0 && ask(0xfe29, FE29_ON, 9) == 0);
	h.scanning = true;
	c.fail = 0x200b;
	c.fail_status = 0x0c;
	CHECK(ask(0xfe37, FE37, 12) == 0x0c && c.scanning);
	/* it will not stop scanning: nothing more is tried */
	c.fail = 0x200c;
	c.fail_status = 0x1f;
	CHECK(ask(0xfe37, FE37, 12) == 0x1f && c.scanning && ctl_saw(&c, 0x200b) == 4);
	c.fail = 0;

	/* no answer to one of our own: a second later bluetoothd is told, and the late answer is not given to it */
	begin(false);
	CHECK(ask(0xfe37, FE37, 12) == 0 && ask(0xfe29, FE29_ON, 9) == 0);
	c.mute = 0x200c;
	send(0xfe37, (const uint8_t *)FE37, 12);
	settle();
	CHECK(got_n == 0 && bt_host_waiting(&h) == 0xfe37);
	send(0x1009, NULL, 0);                  /* held back meanwhile */
	CHECK(ctl_saw(&c, 0x1009) == 0);
	bt_host_tick(&h, now);
	bt_host_tick(&h, now + 999);
	settle();
	CHECK(got_n == 0);
	bt_host_tick(&h, now + 1000);
	c.credits = 1;
	settle();
	CHECK(got_n == 7 + 13 && got[4] == 0x37 && got[5] == 0xfe && got[6] == 0x0c && got[11] == 0x09 && got[12] == 0x10);
	CHECK(noted(BT_DID_GAVE_UP, 0xfe37));
	got_n = 0;
	c.mute = 0;
	ctl_answers(&c, 0x200c, 0, NULL, 0);
	settle();
	CHECK(got_n == 0);
}

static void
test_sets(void)
{
	/* an address before its set */
	begin(true);
	CHECK(ask(0x2035, "\x02\xa1\xa2\xa3\xa4\xa5\xc6", 7) == 0 && c.addressed == 0 && noted(BT_DID_KEPT_ADDR, 0x2035));
	CHECK(ask(0x2036, "\x01", 1) == 0 && ret[0] == 7 && c.addressed == 0);  /* another set */
	CHECK(ask(0x2036, "\x02", 1) == 0 && ret_n == 1 && ret[0] == 7);
	CHECK(c.addressed == 4 && memcmp(c.set_addr, "\xa1\xa2\xa3\xa4\xa5\xc6", 6) == 0);
	CHECK(ctl_saw(&c, 0x2035) == 2);
	CHECK(ask(0x2036, "\x02", 1) == 0 && ctl_saw(&c, 0x2035) == 2);         /* once */
	/* the newest one counts */
	CHECK(ask(0x2035, "\x03\x01\0\0\0\0\xc0", 7) == 0 && ask(0x2035, "\x03\x02\0\0\0\0\xc0", 7) == 0);
	CHECK(ask(0x2036, "\x03", 1) == 0 && c.set_addr[0] == 2);
	/* the controller will not have it: the set's reply says so */
	CHECK(ask(0x2035, "\x04\x01\0\0\0\0\xc0", 7) == 0);
	c.fail = 0x2035;
	c.fail_status = 0x12;
	CHECK(ask(0x2036, "\x04", 1) == 0x12);
	CHECK(ask(0x2035, "\x04\x01\0\0\0\0\xc0", 7) == 0x12);              /* the set is there: its own word */
	c.fail = 0;
	CHECK(ask(0x2036, "\x04", 1) == 0 && (c.addressed >> 4 & 1) == 0);      /* tried once */
	/* forgotten with the sets, and at a reset */
	CHECK(ask(0x2035, "\x05\x01\0\0\0\0\xc0", 7) == 0 && ask(0x203d, NULL, 0) == 0);
	CHECK(ask(0x2036, "\x05", 1) == 0 && (c.addressed >> 5 & 1) == 0);
	CHECK(ask(0x2035, "\x06\x01\0\0\0\0\xc0", 7) == 0 && ask(0x203c, "\x07", 1) == 0 && ask(0x0c03, NULL, 0) == 0);
	CHECK(ask(0x2036, "\x06", 1) == 0 && c.addressed == 0);
	/* room for four */
	begin(true);
	for (char set = 1; set <= 5; set++) {
		char p[7] = { set };

		CHECK(ask(0x2035, p, 7) == (set <= 4 ? 0 : 0x42));
	}
}

static void
test_guard(void)
{
	uint32_t before;

	begin(true);
	before = c.commands;
	CHECK(ask(0xfc01, "\x11\x12\x13\x14\x15\x16", 6) == 0);
	CHECK(ask(0xfc01, "\x11\x12\x13\x14\x15\x17", 6) == 0x0c);
	CHECK(ask(0xfc18, "\0\0\x00\x09\x3d\x00", 6) == 0);
	CHECK(ask(0xfc18, "\0\0\xc0\xc6\x2d\x00", 6) == 0x0c && ask(0xfc18, "", 0) == 0x0c);
	CHECK(ask(0xfc45, "\x01", 1) == 0x0c && ask(0xfc2e, NULL, 0) == 0x0c && ask(0xfc4c, "\0\0\0\0", 4) == 0x0c);
	CHECK(ask(0xfc4e, "\xff\xff\xff\xff", 4) == 0x0c && ask(0xfc27, "\x01\x01", 2) == 0x0c);
	CHECK(c.commands == before);
	CHECK(ask(0xfc27, "\x00\x00", 2) == 0x01 && c.commands == before + 1);
	for (unsigned i = 0; i < h.note_n; i++) {
		CHECK(h.note[i].op != 0xfc01 || h.note[i].sub == -1);   /* no byte of an address for the log */
	}
	/* what the controller knows itself is not answered for it */
	c.knows_err_report = true;
	CHECK(ask(0x0c5a, NULL, 0) == 0 && ret[0] == 1);
	c.fail = 0xfdda;
	c.fail_status = 0x0c;                   /* refused, and not as unknown */
	CHECK(ask(0xfdda, NULL, 0) == 0x0c);
}

/* data passes whole, and nothing of ours goes into the middle of it */
static void
test_data(void)
{
	static const uint8_t acl[] = { 2, 0x0b, 0x20, 0x06, 0x00, 1, 4, 0x0e, 4, 5, 6 };
	static const uint8_t sco[] = { 3, 0x0b, 0x00, 0x03, 1, 4, 2 };
	static const uint8_t iso[] = { 5, 0x0b, 0x40, 0x04, 0x40, 1, 4, 1, 3 };
	static uint8_t big[5 + 1021];

	begin(false);
	write_bytes(acl, sizeof(acl));
	write_bytes(sco, sizeof(sco));
	write_bytes(iso, sizeof(iso));
	settle();
	CHECK(c.data == 3 && got_n == sizeof(acl) + sizeof(sco) + sizeof(iso));
	CHECK(memcmp(got, acl, sizeof(acl)) == 0 && memcmp(got + sizeof(acl), sco, sizeof(sco)) == 0 &&
	    memcmp(got + sizeof(acl) + sizeof(sco), iso, sizeof(iso)) == 0);
	got_n = 0;
	/* a scan's three steps while a long packet is half sent */
	CHECK(ask(0xfe37, FE37, 12) == 0 && ask(0xfe29, FE29_ON, 9) == 0);
	big[0] = 2;
	big[3] = 1021 & 0xff;
	big[4] = 1021 >> 8;
	send(0xfe37, (const uint8_t *)FE37, 12);
	write_bytes(big, 100);
	settle();
	CHECK(c.in_n == 100 && got_n == 0);
	write_bytes(big + 100, sizeof(big) - 100);
	settle();
	CHECK(c.data == 4 && got_n == 7 + sizeof(big) && c.scanning);
	got_n = 0;
	/* an answer of ours waits for the end of the controller's data */
	{
		uint8_t out[BT_HOST_OUT_MAX];

		CHECK(bt_host_from_controller(&h, 2, out) == 1);
		send(0xfc4e, NULL, 0);
		CHECK(bt_host_next_event(&h, out) == 0);
		for (int i = 0; i < 4; i++) {
			CHECK(bt_host_from_controller(&h, 0, out) == 1);
		}
		CHECK(bt_host_next_event(&h, out) == 7 && out[6] == 0x0c);
	}
	/* bytes that begin nothing go no further */
	write_bytes((const uint8_t *)"\0\x04\x99", 3);
	CHECK(h.strays == 3 && c.in_n == 0);
}

/* a new client has nothing of the last one's */
static void
test_client(void)
{
	begin(false);
	CHECK(ask(0xfe37, FE37, 12) == 0 && ask(0xfe29, FE29_ON, 9) == 0);
	c.mute = 0x1009;
	send(0x1009, NULL, 0);
	send(0xfc4e, NULL, 0);
	write_bytes((const uint8_t *)"\x01\x01\x10", 3);
	bt_host_client(&h);
	CHECK(bt_host_waiting(&h) == 0 && h.scanning && h.note_n == 0);
	settle();
	CHECK(got_n == 0);
	c.mute = 0;
	c.credits = 1;
	start();
}

/* any commands, any refusals: one reply each, under the opcode it was sent with */
static void
test_any(void)
{
	static const uint16_t ops[] = { 0x0c03, 0x1009, 0x2001, 0x2007, 0x200b, 0x200c, 0x2035, 0x2036, 0x203c, 0x203d, 0x2041, 0x2042,
		0x204a, 0x0c5a, 0x0c5b, 0xfc01, 0xfc18, 0xfc27, 0xfce2, 0xfdda, 0xfdfd, 0xfe29, 0xfe37, 0xfe3b, 0xfe2c, 0x0405 };
	static const uint8_t bad[] = { 0x01, 0x0c, 0x12, 0x42, 0x1f };

	srand(27);
	for (int round = 0; round < 1500; round++) {
		begin(rand() & 1);
		c.refuses_by_status = rand() & 1;
		c.credit_later = rand() & 1;
		chunk = 1 + (unsigned)rand() % 30;
		for (int i = 0; i < 20; i++) {
			uint16_t op = ops[(unsigned)rand() % (sizeof(ops) / sizeof(ops[0]))];
			char p[32];
			uint8_t n = (uint8_t)(rand() % 20);

			for (unsigned k = 0; k < sizeof(p); k++) {
				p[k] = (char)(rand() % 6);
			}
			if (op == 0xfe37 || op == 0xfe29 || op == 0x2041 || op == 0x2042 || op == 0x200b || op == 0x200c) {
				memcpy(p, op == 0xfe37 ? FE37 : op == 0x2041 ? P2041 : "\x01\x01\0\0\0\0\0\0\0", op == 0xfe37 ? 12 : 8);
				n = op == 0xfe37 ? 12 : op == 0xfe29 ? 9 : op == 0x2041 ? 8 : op == 0x2042 ? 6 : op == 0x200b ? 7 : 2;
				if (op == 0x200b) {
					memcpy(p, "\x01\x40\x00\x30\x00\x01\x00", 7);
				}
				p[0] = op == 0xfe37 || op == 0x2041 ? 1 : (char)(rand() & 1);
			} else if (n < 8) {
				n = 8;
			}
			c.fail = rand() % 3 == 0 ? ops[(unsigned)rand() % (sizeof(ops) / sizeof(ops[0]))] : 0;
			c.fail_status = bad[(unsigned)rand() % sizeof(bad)];
			(void)ask(op, p, n);
			CHECK(h.lost == 0 && !h.own.live && h.held_n == 0 && bt_host_waiting(&h) == 0);
			CHECK(h.scanning == c.scanning);
		}
	}
	chunk = 1;
}

/* any bytes at all, from both sides: no more than a packet comes out, and it never sticks or oversteps (the sanitizers) */
static void
test_noise(void)
{
	uint8_t out[BT_HOST_OUT_MAX];

	begin(true);
	for (uint32_t i = 0; i < 400000; i++) {
		uint8_t b = rand() % 3 != 0 ? (uint8_t)(rand() % 6) : (uint8_t)rand();

		switch (rand() % 5) {
		case 0:
		case 1:
			CHECK(bt_host_from_client(&h, b, out) <= sizeof(out));
			break;
		case 2:
		case 3:
			CHECK(bt_host_from_controller(&h, b, out) <= sizeof(out));
			break;
		default:
			CHECK(bt_host_next_event(&h, out) <= sizeof(out) && bt_host_next_command(&h, out) <= sizeof(out));
			bt_host_tick(&h, i);
			(void)bt_host_say(&h);
			break;
		}
		if (i % 20000 == 0) {
			bt_host_client(&h);
		}
	}
}

int
main(void)
{
	test_start();
	test_families();
	test_rescan_failures();
	test_sets();
	test_guard();
	test_data();
	test_client();
	test_any();
	test_noise();
	printf("bt_host_test: ok\n");
	return 0;
}
