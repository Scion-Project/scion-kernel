/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/bt_census_test.c: drivers/bluetooth/bcm4361/hakios.bt_census.h (bt_census=N, the count-only census of what passes
 * between bluetoothd and the Galaxy S9's BCM4361) on a computer, under the address and undefined-behaviour sanitizers
 * (tools/bt-census-test.sh). Both directions are taken as hostile: the chip passes on what radio peers send.
 *
 * What is checked:
 *   - the tables: every command an HCI opcode once, every event once, a name each;
 *   - RSSI buckets at each boundary, 127 as "none";
 *   - discovery: an LE Advertising Report (legacy, two reports in one event), an Extended one, a Directed one, Inquiry
 *     Results 02 (no RSSI), 22 (two responses) and 2F are counted as reports with their RSSI; the same address twice is
 *     one address, another a second; a report past the bytes kept is counted without RSSI;
 *   - commands: Write Scan Enable's value kept, a Command Complete of 00 and a Command Status of 0C counted against
 *     their opcodes; an opcode not in the table ignored; an event the host sends ignored;
 *   - SMP: a Pairing Request to the chip, a Pairing Failed from it with its reason, on channels 6 and 7; ATT (channel 4)
 *     and a continuation fragment not read as SMP;
 *   - framing: bytes that are not a packet counted once a run; a stream fed in pieces equals one fed a byte at a time;
 *   - privacy: the summary of two streams that differ only in the neighbours' addresses, names and advertising data,
 *     and in SMP's keys, is the same text, and never holds the advertised name;
 *   - every line fits BT_CENSUS_LINE_MAX with every counter at 9999999; a short buffer is cut and NUL-terminated;
 *   - 300000 mutated streams in both directions: nothing read or written out of bounds (the sanitizers), the lines
 *     always NUL-terminated within their room.
 */
#include <stdio.h>
#include <stdlib.h>
#include "../drivers/bluetooth/bcm4361/hakios.bt_census.h"

static int failures, checks;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint32_t seed = 0x5eed1212u;

static uint32_t
mut(void)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	return seed;
}

static void
feed(struct bt_census *c, bool to_chip, const uint8_t *b, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		bt_census_byte(c, to_chip, b[i]);
	}
}

static int
cmd(const char *name)
{
	for (unsigned i = 0; i < BT_CENSUS_CMD_N; i++) {
		if (strcmp(bt_census_cmds[i].name, name) == 0) {
			return (int)i;
		}
	}
	return -1;
}

static int
evt(const char *name)
{
	for (unsigned i = 0; i < BT_CENSUS_EVT_N; i++) {
		if (strcmp(bt_census_evts[i].name, name) == 0) {
			return (int)i;
		}
	}
	return -1;
}

/* all lines into one text */
static void
text(const struct bt_census *c, char *out, size_t room)
{
	char line[BT_CENSUS_LINE_MAX];

	out[0] = 0;
	for (unsigned i = 0; bt_census_line(c, i, line, sizeof(line)); i++) {
		CHECK(strlen(line) < sizeof(line), "line %u not terminated", i);
		strncat(out, line, room - strlen(out) - 2);
		strcat(out, "\n");
	}
}

/* an LE Advertising Report with two reports, the given address bytes and name in the data */
static size_t
le_report(uint8_t *b, uint8_t a0, const char *name, int8_t rssi1, int8_t rssi2)
{
	size_t n = 0, nl = strlen(name);
	uint8_t *len;

	b[n++] = 4;
	b[n++] = 0x3E;
	len = &b[n++];
	b[n++] = 0x02;
	b[n++] = 2;                             /* two reports */
	b[n++] = 0x00;                          /* ADV_IND */
	b[n++] = 0x01;                          /* random address */
	for (int i = 0; i < 6; i++) {
		b[n++] = (uint8_t)(a0 + i);
	}
	b[n++] = (uint8_t)(nl + 2);
	b[n++] = (uint8_t)(nl + 1);
	b[n++] = 0x09;                          /* Complete Local Name */
	memcpy(b + n, name, nl);
	n += nl;
	b[n++] = (uint8_t)rssi1;
	b[n++] = 0x04;                          /* SCAN_RSP, the same address */
	b[n++] = 0x01;
	for (int i = 0; i < 6; i++) {
		b[n++] = (uint8_t)(a0 + i);
	}
	b[n++] = 0;
	b[n++] = (uint8_t)rssi2;
	*len = (uint8_t)(n - 3);
	return n;
}

static void
test_tables(void)
{
	for (unsigned i = 0; i < BT_CENSUS_CMD_N; i++) {
		CHECK(bt_census_cmds[i].name != NULL && bt_census_cmds[i].name[0] != 0, "command %u: no name", i);
		CHECK((bt_census_cmds[i].opcode >> 10) != 0x3F, "command %04x: a vendor command", bt_census_cmds[i].opcode);
		for (unsigned j = 0; j < i; j++) {
			CHECK(bt_census_cmds[i].opcode != bt_census_cmds[j].opcode, "command %04x twice", bt_census_cmds[i].opcode);
		}
	}
	for (unsigned i = 0; i < BT_CENSUS_EVT_N; i++) {
		CHECK(bt_census_evts[i].name != NULL && bt_census_evts[i].name[0] != 0, "event %u: no name", i);
		CHECK(bt_census_evts[i].status_at < 8, "event %04x: status beyond the bytes read", bt_census_evts[i].code);
		for (unsigned j = 0; j < i; j++) {
			CHECK(bt_census_evts[i].code != bt_census_evts[j].code, "event %04x twice", bt_census_evts[i].code);
		}
	}
}

static void
test_rssi(void)
{
	static const struct { int r; unsigned b; } t[] = {
		{ 20, 0 }, { -50, 0 }, { -51, 1 }, { -60, 1 }, { -61, 2 }, { -70, 2 }, { -71, 3 }, { -80, 3 }, { -81, 4 },
		{ -90, 4 }, { -91, 5 }, { -127, 5 }, { -128, 5 }, { 126, 0 }, { 127, 6 },
	};

	for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		CHECK(bt_census_rssi_bucket((int8_t)t[i].r) == t[i].b, "RSSI %d: bucket %u, not %u", t[i].r,
		    bt_census_rssi_bucket((int8_t)t[i].r), t[i].b);
	}
}

static void
test_discovery(void)
{
	struct bt_census c;
	uint8_t b[300];
	size_t n;

	bt_census_reset(&c);
	n = le_report(b, 0x10, "Neighbour", -45, -77);
	feed(&c, false, b, n);
	CHECK(c.le_reports == 2, "LE reports %u", c.le_reports);
	CHECK(c.rssi[0] == 1 && c.rssi[3] == 1, "RSSI %u %u", c.rssi[0], c.rssi[3]);
	CHECK(bt_census_distinct(&c) == 1, "one address heard twice: %u", bt_census_distinct(&c));
	CHECK(c.evt[evt("le-adv-report")] == 1, "the event counted");
	n = le_report(b, 0x90, "Other", -95, 127);
	feed(&c, false, b, n);
	CHECK(c.le_reports == 4 && c.rssi[5] == 1 && c.rssi[6] == 1, "second event: %u reports", c.le_reports);
	CHECK(bt_census_distinct(&c) == 2, "two addresses: %u", bt_census_distinct(&c));

	/* Extended Advertising Report: one report, RSSI -62, 3 bytes of data */
	{
		uint8_t e[] = { 4, 0x3E, 2 + 24 + 3, 0x0D, 1, 0x13, 0x00, 0x00, 1, 2, 3, 4, 5, 6, 1, 0, 0xFF, 0x7F, (uint8_t)-62,
			        0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0xAA, 0xBB, 0xCC };

		feed(&c, false, e, sizeof(e));
		CHECK(c.le_ext_reports == 1 && c.rssi[2] == 1, "extended: %u, RSSI bucket %u", c.le_ext_reports, c.rssi[2]);
	}
	/* Extended, two reports in one event: the second's RSSI (-92) found past the first's 2 data bytes */
	{
		uint8_t e[3 + 2 + 2 * 24 + 2 + 1];

		memset(e, 0, sizeof(e));
		e[0] = 4;
		e[1] = 0x3E;
		e[2] = (uint8_t)(sizeof(e) - 3);
		e[3] = 0x0D;
		e[4] = 2;
		e[5 + 13] = (uint8_t)-30;
		e[5 + 23] = 2;
		e[5 + 24 + 2 + 3] = 0x55;
		e[5 + 24 + 2 + 13] = (uint8_t)-92;
		e[5 + 24 + 2 + 23] = 1;
		feed(&c, false, e, sizeof(e));
		CHECK(c.le_ext_reports == 3 && c.rssi[0] == 2 && c.rssi[5] == 2, "two extended: %u, %u %u", c.le_ext_reports,
		    c.rssi[0], c.rssi[5]);
		c.rssi[0] -= 1;
		c.rssi[5] -= 1;
	}
	/* Directed: RSSI -55 */
	{
		uint8_t d[] = { 4, 0x3E, 2 + 16, 0x0B, 1, 0x01, 0x01, 9, 9, 9, 9, 9, 9, 0x01, 1, 1, 1, 1, 1, 1, (uint8_t)-55 };

		feed(&c, false, d, sizeof(d));
		CHECK(c.le_direct_reports == 1 && c.rssi[1] == 1, "directed: %u", c.le_direct_reports);
	}
	/* Inquiry Result (02): no RSSI */
	{
		uint8_t r[3 + 15] = { 4, 0x02, 15, 1, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 1, 0, 0, 0x0C, 0x02, 0x5A, 0, 0 };

		feed(&c, false, r, sizeof(r));
		CHECK(c.inquiry_reports == 1 && c.rssi[6] == 2, "inquiry 02: %u, none %u", c.inquiry_reports, c.rssi[6]);
	}
	/* Inquiry Result with RSSI (22), two responses: -40 and -85 */
	{
		uint8_t r[3 + 1 + 28];

		memset(r, 0, sizeof(r));
		r[0] = 4;
		r[1] = 0x22;
		r[2] = 29;
		r[3] = 2;
		r[4] = 0xB1;
		r[4 + 13] = (uint8_t)-40;
		r[18] = 0xB2;
		r[18 + 13] = (uint8_t)-85;
		feed(&c, false, r, 3 + 29);
		CHECK(c.inquiry_reports == 3 && c.rssi[0] == 2 && c.rssi[4] == 1, "inquiry 22: %u", c.inquiry_reports);
	}
	/* Extended Inquiry Result (2F): 255 bytes, RSSI -65 at 14 */
	{
		uint8_t r[3 + 255];

		memset(r, 0, sizeof(r));
		r[0] = 4;
		r[1] = 0x2F;
		r[2] = 255;
		r[3] = 1;
		r[4] = 0xC1;
		r[3 + 14] = (uint8_t)-65;
		memcpy(r + 3 + 15, "\x0b\x09SecretName", 12);
		feed(&c, false, r, sizeof(r));
		CHECK(c.inquiry_reports == 4 && c.rssi[2] == 2, "inquiry 2F: %u, bucket %u", c.inquiry_reports, c.rssi[2]);
		CHECK(c.evt[evt("ext-inquiry-result")] == 1, "2F counted as an event");
	}
	/* a legacy report whose data runs past the bytes kept: counted, RSSI not read */
	{
		uint8_t r[3 + 2 + 10 + 60];
		uint32_t before = 0;

		for (unsigned i = 0; i < BT_CENSUS_RSSI_N; i++) {
			before += c.rssi[i];
		}
		memset(r, 0, sizeof(r));
		r[0] = 4;
		r[1] = 0x3E;
		r[2] = 2 + 10 + 60;
		r[3] = 0x02;
		r[4] = 1;
		r[5 + 8] = 59;
		feed(&c, false, r, sizeof(r));
		CHECK(c.le_reports == 5, "long report counted: %u", c.le_reports);
		for (unsigned i = 0; i < BT_CENSUS_RSSI_N; i++) {
			before -= c.rssi[i];
		}
		CHECK(before == 0, "no RSSI for a report not kept whole");
	}
}

static void
test_commands(void)
{
	struct bt_census c;
	const uint8_t scan_enable[] = { 1, 0x1A, 0x0C, 1, 0x03 };
	const uint8_t complete[] = { 4, 0x0E, 4, 1, 0x1A, 0x0C, 0x00 };
	const uint8_t inquiry[] = { 1, 0x01, 0x04, 5, 0x33, 0x8B, 0x9E, 8, 0 };
	const uint8_t status[] = { 4, 0x0F, 4, 0x0C, 1, 0x01, 0x04 };
	const uint8_t other[] = { 1, 0x03, 0x0C, 0, 4, 0x0E, 4, 1, 0x03, 0x0C, 0x00 };
	const uint8_t host_event[] = { 4, 0x0E, 4, 1, 0x1A, 0x0C, 0x00 };
	const uint8_t lkreq[] = { 4, 0x17, 6, 1, 2, 3, 4, 5, 6 };
	const uint8_t ssp_fail[] = { 4, 0x36, 7, 0x05, 1, 2, 3, 4, 5, 6 };
	const uint8_t disc[] = { 4, 0x05, 4, 0x00, 0x40, 0x00, 0x13 };
	const uint8_t le_conn_fail[] = { 4, 0x3E, 19, 0x01, 0x3E, 0, 0, 0, 0, 1, 1, 2, 3, 4, 5, 6, 0, 0, 0, 0, 0, 0, 0 };
	int se = cmd("scan-enable"), iq = cmd("inquiry");

	bt_census_reset(&c);
	feed(&c, true, scan_enable, sizeof(scan_enable));
	feed(&c, false, complete, sizeof(complete));
	feed(&c, true, inquiry, sizeof(inquiry));
	feed(&c, false, status, sizeof(status));
	CHECK(se >= 0 && c.cmd_sent[se] == 1 && c.cmd_ok[se] == 1 && c.cmd_bad[se] == 0 && c.cmd_p0[se] == 3,
	    "scan-enable %u/%u/%u [%02x]", c.cmd_sent[se], c.cmd_ok[se], c.cmd_bad[se], c.cmd_p0[se]);
	CHECK(iq >= 0 && c.cmd_sent[iq] == 1 && c.cmd_ok[iq] == 0 && c.cmd_bad[iq] == 1 && c.cmd_last_bad[iq] == 0x0C,
	    "inquiry %u/%u/%u", c.cmd_sent[iq], c.cmd_ok[iq], c.cmd_bad[iq]);
	{
		uint32_t changes = c.changes;

		feed(&c, true, other, 4);
		feed(&c, false, other + 4, sizeof(other) - 4);
		feed(&c, true, host_event, sizeof(host_event));
		CHECK(c.changes == changes, "an opcode not counted, and an event from the host, change nothing");
	}
	feed(&c, false, lkreq, sizeof(lkreq));
	feed(&c, false, ssp_fail, sizeof(ssp_fail));
	feed(&c, false, disc, sizeof(disc));
	feed(&c, false, le_conn_fail, sizeof(le_conn_fail));
	{
		char line[BT_CENSUS_LINE_MAX];

		CHECK(bt_census_line(&c, 1, line, sizeof(line)) && strstr(line, " inquiry 1/0/1(last 0c)") != NULL &&
		    strstr(line, " scan-enable 1/1/0[03]") != NULL, "commands line: %s", line);
		CHECK(bt_census_line(&c, 2, line, sizeof(line)) && strstr(line, "ssp-complete 1(1 not 00, last 05)") != NULL,
		    "events line: %s", line);
	}
	CHECK(c.evt[evt("link-key-request")] == 1, "link key request");
	CHECK(c.evt[evt("ssp-complete")] == 1 && c.evt_bad[evt("ssp-complete")] == 1 &&
	    c.evt_last_bad[evt("ssp-complete")] == 0x05, "ssp-complete failed 05");
	CHECK(c.evt_last_bad[evt("disconnect(reason)")] == 0x13, "disconnect reason 13");
	CHECK(c.evt_last_bad[evt("le-conn-complete")] == 0x3E, "LE connection failed 3E");
}

static void
test_smp(void)
{
	struct bt_census c;
	/* ACL handle 0x040, PB 10 (first), L2CAP length 7 channel 6: Pairing Request */
	const uint8_t req[] = { 2, 0x40, 0x20, 11, 0, 7, 0, 6, 0, 0x01, 0x03, 0x00, 0x2D, 0x10, 0x0F, 0x0F };
	/* from the chip: Pairing Failed, reason 08 (unspecified), on channel 7 (BR/EDR) */
	const uint8_t fail[] = { 2, 0x40, 0x20, 6, 0, 2, 0, 7, 0, 0x05, 0x08 };
	/* ATT on channel 4, and a continuation whose bytes look like SMP */
	const uint8_t att[] = { 2, 0x40, 0x20, 5, 0, 1, 0, 4, 0, 0x01 };
	const uint8_t cont[] = { 2, 0x40, 0x10, 5, 0, 1, 0, 6, 0, 0x01 };
	/* an SMP Pairing Confirm with its 16 value bytes */
	uint8_t confirm[5 + 4 + 17];

	bt_census_reset(&c);
	feed(&c, true, req, sizeof(req));
	feed(&c, false, fail, sizeof(fail));
	feed(&c, false, att, sizeof(att));
	feed(&c, false, cont, sizeof(cont));
	memset(confirm, 0x77, sizeof(confirm));
	confirm[0] = 2;
	confirm[1] = 0x40;
	confirm[2] = 0x20;
	confirm[3] = 4 + 17;
	confirm[4] = 0;
	confirm[5] = 17;
	confirm[6] = 0;
	confirm[7] = 6;
	confirm[8] = 0;
	confirm[9] = 0x03;
	feed(&c, true, confirm, sizeof(confirm));
	CHECK(c.smp_to_chip[1] == 1 && c.smp_to_chip[3] == 1, "SMP to chip: %u %u", c.smp_to_chip[1], c.smp_to_chip[3]);
	CHECK(c.smp_from_chip[5] == 1 && c.smp_fail_from_chip == 0x08, "SMP failed from chip, reason %02x",
	    c.smp_fail_from_chip);
	CHECK(c.smp_from_chip[1] == 0, "ATT and a continuation are not SMP");
	CHECK(c.acl_to_chip == 2 && c.acl_from_chip == 3, "ACL %u/%u", c.acl_to_chip, c.acl_from_chip);
}

static void
test_framing(void)
{
	struct bt_census a, b;
	uint8_t s[400];
	size_t n = 0;

	bt_census_reset(&a);
	bt_census_reset(&b);
	s[n++] = 0x00;
	s[n++] = 0x99;
	s[n++] = 0xFF;                          /* not a packet: one run */
	n += le_report(s + n, 0x20, "Piece", -66, -66);
	s[n++] = 0x07;                          /* a second run */
	n += le_report(s + n, 0x30, "Piece", -66, -66);
	feed(&a, false, s, n);
	for (size_t at = 0; at < n;) {
		size_t k = 1 + mut() % 17;

		if (k > n - at) {
			k = n - at;
		}
		bt_census_bytes(&b, false, s + at, k);
		at += k;
	}
	CHECK(a.junk_from_chip == 2, "two runs of junk: %u", a.junk_from_chip);
	CHECK(memcmp(&a, &b, sizeof(a)) == 0, "pieces and bytes give the same census");
}

/* the same traffic with other neighbours and other keys: the same text, with no name in it */
static void
test_privacy(void)
{
	struct bt_census a, b;
	static char ta[8192], tb[8192];
	uint8_t s[300];
	size_t n;
	uint8_t smp[5 + 4 + 17];

	bt_census_reset(&a);
	bt_census_reset(&b);
	n = le_report(s, 0x40, "AlicesHeadphones", -58, -58);
	feed(&a, false, s, n);
	n = le_report(s, 0xC0, "BobsWatchXYZ1234", -58, -58);
	feed(&b, false, s, n);
	memset(smp, 0x11, sizeof(smp));
	smp[0] = 2; smp[1] = 1; smp[2] = 0x20; smp[3] = 21; smp[4] = 0; smp[5] = 17; smp[6] = 0; smp[7] = 6; smp[8] = 0;
	smp[9] = 0x04;
	feed(&a, false, smp, sizeof(smp));
	memset(smp + 10, 0xEE, 16);
	feed(&b, false, smp, sizeof(smp));
	text(&a, ta, sizeof(ta));
	text(&b, tb, sizeof(tb));
	CHECK(strcmp(ta, tb) == 0, "the text depends on who was heard:\n%s---\n%s", ta, tb);
	CHECK(strstr(ta, "Alice") == NULL && strstr(tb, "Bob") == NULL, "a name in the text");
	CHECK(strstr(ta, "40:41") == NULL && strstr(ta, "41 42") == NULL, "address bytes in the text");
	/* the SMP packet carried a key (0xEE..): no byte of it is left in the reader once the packet is counted */
	for (size_t i = 0; i < sizeof(b.from_chip.keep); i++) {
		CHECK(b.from_chip.keep[i] == 0, "key byte %zu left in the reader: %02x", i, b.from_chip.keep[i]);
	}
}

static void
test_lines(void)
{
	struct bt_census c;
	char line[BT_CENSUS_LINE_MAX], small[23];

	memset(&c, 0, sizeof(c));
	for (unsigned i = 0; i < BT_CENSUS_CMD_N; i++) {
		c.cmd_sent[i] = c.cmd_ok[i] = c.cmd_bad[i] = 9999999;
		c.cmd_last_bad[i] = c.cmd_p0[i] = 0xFF;
	}
	for (unsigned i = 0; i < BT_CENSUS_EVT_N; i++) {
		c.evt[i] = c.evt_bad[i] = 9999999;
		c.evt_last_bad[i] = 0xFF;
	}
	for (unsigned i = 0; i < 16; i++) {
		c.smp_to_chip[i] = c.smp_from_chip[i] = 9999999;
	}
	for (unsigned i = 0; i < BT_CENSUS_RSSI_N; i++) {
		c.rssi[i] = 9999999;
	}
	memset(c.heard, 0xFF, sizeof(c.heard));
	c.inquiry_reports = c.le_reports = c.le_ext_reports = c.le_direct_reports = 9999999;
	c.acl_to_chip = c.acl_from_chip = c.junk_to_chip = c.junk_from_chip = 9999999;
	for (unsigned i = 0; i < 4; i++) {
		char big[4096];

		CHECK(bt_census_line(&c, i, big, sizeof(big)), "line %u", i);
		CHECK(strlen(big) + 1 <= BT_CENSUS_LINE_MAX, "line %u is %zu bytes", i, strlen(big) + 1);
		CHECK(bt_census_line(&c, i, small, sizeof(small)) && strlen(small) == sizeof(small) - 1 &&
		    strncmp(small, big, sizeof(small) - 1) == 0, "line %u cut", i);
	}
	CHECK(!bt_census_line(&c, 4, line, sizeof(line)), "four lines");
	CHECK(bt_census_distinct(&c) == 256, "all bits: %u", bt_census_distinct(&c));
	bt_census_reset(&c);
	CHECK(bt_census_line(&c, 1, line, sizeof(line)) && strstr(line, " none") != NULL, "no commands: %s", line);
}

static void
test_fuzz(void)
{
	struct bt_census c;
	uint8_t s[1024];
	char line[BT_CENSUS_LINE_MAX];

	bt_census_reset(&c);
	for (int round = 0; round < 300000; round++) {
		size_t n = 1 + mut() % sizeof(s);
		bool to_chip = (mut() & 1) != 0;

		for (size_t i = 0; i < n; i++) {
			uint32_t r = mut();

			/* mostly plausible: a type byte, then lengths and codes worth having */
			s[i] = (r & 7) == 0 ? (uint8_t)(1 + (r >> 8) % 4) : (r & 7) == 1 ? 0x3E : (uint8_t)(r >> 16);
		}
		bt_census_bytes(&c, to_chip, s, n);
		if (round % 1000 == 0) {
			for (unsigned i = 0; i < 4; i++) {
				size_t room = 1 + mut() % sizeof(line);

				bt_census_line(&c, i, line, room);
				CHECK(strlen(line) < room, "line %u past its room", i);
			}
			if (mut() % 4 == 0) {
				bt_census_restart(&c);
			}
		}
	}
}

int
main(void)
{
	test_tables();
	test_rssi();
	test_discovery();
	test_commands();
	test_smp();
	test_framing();
	test_privacy();
	test_lines();
	test_fuzz();
	printf("bt_census_test: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
