/*
 * A scan through the shared Bluetooth half (hakios.bcm_bt.h): the USB console's "bt scan", and bt_scan=1. An inquiry, then an
 * active LE scan; every device heard, once, at the end. The chip passes on what radio peers send, so every count and length in
 * an event is taken as hostile (tools/bcm-bt-parsers-test.sh runs the parsers below, as they stand, against made-up events).
 */
#include <libkern/libkern.h>
#include <sys/hakios.log.h>
#include <sys/systm.h>
#include "hakios.bcm_bt_internal.h"

#define HCI_SET_EVENT_MASK      0x0C01
#define HCI_WRITE_INQUIRY_MODE  0x0C45
#define HCI_INQUIRY             0x0401
#define HCI_LE_SET_SCAN_PARAMS  0x200B
#define HCI_LE_SET_SCAN_ENABLE  0x200C
#define SCAN_MAX                48

static bool inquiry_done;

struct seen {
	uint8_t  addr[6];               /* as HCI sends it, little-endian */
	uint8_t  le;                    /* 0 BR/EDR, 1 LE */
	uint8_t  addr_type;
	int8_t   rssi;
	uint32_t cod;
	uint16_t hits;
	char     name[33];
};
static struct seen seen[SCAN_MAX];
static unsigned nseen, nreports;

/* a name from EIR or advertising data: 0x09 complete name, else 0x08 shortened */
static void
ad_name(const uint8_t *ad, unsigned len, char *name, size_t cap)
{
	bool complete = false;

	for (unsigned i = 0; i + 1 < len && ad[i] != 0; i += 1u + ad[i]) {
		unsigned l = ad[i], type = ad[i + 1], k = 0;

		if (i + 1 + l > len || l < 2 || (type != 0x08 && type != 0x09) || (complete && type == 0x08)) {
			continue;
		}
		for (unsigned j = 0; j < l - 1 && k + 1 < cap; j++) {
			uint8_t c = ad[i + 2 + j];

			name[k++] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
		}
		name[k] = 0;
		complete = type == 0x09;
	}
}

static struct seen *
seen_at(const uint8_t *addr, uint8_t le)
{
	for (unsigned i = 0; i < nseen; i++) {
		if (seen[i].le == le && memcmp(seen[i].addr, addr, 6) == 0) {
			return &seen[i];
		}
	}
	if (nseen == SCAN_MAX) {
		return NULL;
	}
	memset(&seen[nseen], 0, sizeof(seen[0]));
	memcpy(seen[nseen].addr, addr, 6);
	seen[nseen].le = le;
	seen[nseen].rssi = 127;
	return &seen[nseen++];
}

static void
heard(const uint8_t *addr, uint8_t le, uint8_t addr_type, int rssi, uint32_t cod, const uint8_t *ad, unsigned adlen)
{
	struct seen *s = seen_at(addr, le);

	nreports++;
	if (s == NULL) {
		return;
	}
	s->hits++;
	s->addr_type = addr_type;
	if (rssi != 127) {
		s->rssi = (int8_t)rssi;
	}
	if (cod != 0) {
		s->cod = cod;
	}
	if (ad != NULL && adlen != 0) {
		char name[sizeof(s->name)] = "";

		ad_name(ad, adlen, name, sizeof(name));
		if (name[0] != 0) {
			strlcpy(s->name, name, sizeof(s->name));
		}
	}
}

/* Inquiry Result (02), with RSSI (22), Extended (2f), Inquiry Complete (01), LE Advertising Report (3e/02) */
static void
scan_event(__unused void *ctx, const uint8_t *event)
{
	unsigned len = event[1];
	const uint8_t *p = event + 2;

	switch (event[0]) {
	case 0x01:
		inquiry_done = true;
		break;
	case 0x02:
		for (unsigned i = 0; len >= 1 && i < p[0] && 1 + 14 * (i + 1) <= len; i++) {
			const uint8_t *r = p + 1 + 14 * i;

			heard(r, 0, 0, 127, (uint32_t)r[9] | (uint32_t)r[10] << 8 | (uint32_t)r[11] << 16, NULL, 0);
		}
		break;
	case 0x22:
		for (unsigned i = 0; len >= 1 && i < p[0] && 1 + 14 * (i + 1) <= len; i++) {
			const uint8_t *r = p + 1 + 14 * i;

			heard(r, 0, 0, (int8_t)r[13], (uint32_t)r[8] | (uint32_t)r[9] << 8 | (uint32_t)r[10] << 16, NULL, 0);
		}
		break;
	case 0x2F:
		if (len >= 15) {
			const uint8_t *r = p + 1;

			heard(r, 0, 0, (int8_t)r[13], (uint32_t)r[8] | (uint32_t)r[9] << 8 | (uint32_t)r[10] << 16, r + 14,
			    len - 15);
		}
		break;
	case 0x3E:
		if (len >= 2 && p[0] == 0x02) {
			unsigned n = p[1], at = 2;

			for (unsigned i = 0; i < n && at + 10 <= len; i++) {
				unsigned dlen = p[at + 8];

				if (at + 10 + dlen > len) {
					break;
				}
				heard(p + at + 2, 1, p[at + 1], (int8_t)p[at + 9 + dlen], 0, p + at + 9, dlen);
				at += 10 + dlen;
			}
		}
		break;
	default:
		break;
	}
}

/* read events for up to ms, or until until_set is set, and pass each to scan_event() */
static void
collect(uint32_t ms, volatile bool *until_set)
{
	const struct bcm_link_ops *o = bt_port->link.ops;
	uint64_t until = o->deadline_ms(ms);

	while (!o->passed(until) && (until_set == NULL || !*until_set)) {
		int c = bt_getc();

		if (c < 0) {
			bt_sleep_ms(1);
			continue;
		}
		if (h4_rx_byte(&bt_port->link.rx, (uint8_t)c) == H4_RX_EVENT) {
			scan_event(NULL, bt_port->link.rx.event);
		}
	}
}

/*
 * A scan: Set Event Mask with LE Meta (bit 61) on, Write Inquiry Mode 2 (results with RSSI and EIR, so names), a general
 * inquiry (LAP 9e8b33) of 6 x 1.28 s, then an active LE scan of 5 s; every device heard, once, at the end (its kind and
 * how strong it is alone, where the link says no address: a name can be its owner's).
 */
void
bt_scan(void)
{
	static const uint8_t mask[8] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0x1f, 0x00, 0x20 };
	static const uint8_t mode = 2, inquiry[5] = { 0x33, 0x8b, 0x9e, 6, 0 };
	static const uint8_t le_params[7] = { 1, 0x60, 0x00, 0x30, 0x00, 0, 0 }, le_on[2] = { 1, 1 }, le_off[2] = { 0, 0 };
	unsigned classic = 0;

	nseen = 0;
	nreports = 0;
	inquiry_done = false;
	bt_port->link.event = scan_event;
	say("bt: scan: Set Event Mask (LE Meta on), Write Inquiry Mode 2; an inquiry of 7.7 s, then an LE scan of 5 s\n");
	if (!bt_command(HCI_SET_EVENT_MASK, mask, sizeof(mask), NULL, NULL, BCM_LINK_TIMEOUT_MS, false) ||
	    !bt_command(HCI_WRITE_INQUIRY_MODE, &mode, 1, NULL, NULL, BCM_LINK_TIMEOUT_MS, false)) {
		say("bt: scan: the chip refused its setup\n");
	}
	if (bcm_link_start(&bt_port->link, HCI_INQUIRY, inquiry, sizeof(inquiry))) {
		collect(10000, &inquiry_done);
		say("bt: scan: the inquiry %s, %u reports\n", inquiry_done ? "ended (Inquiry Complete)" : "not ended in 10 s",
		    nreports);
	} else {
		say("bt: scan: Inquiry (0401) not started\n");
	}
	classic = nseen;
	if (bt_command(HCI_LE_SET_SCAN_PARAMS, le_params, sizeof(le_params), NULL, NULL, BCM_LINK_TIMEOUT_MS, false) &&
	    bt_command(HCI_LE_SET_SCAN_ENABLE, le_on, sizeof(le_on), NULL, NULL, BCM_LINK_TIMEOUT_MS, false)) {
		collect(5000, NULL);
		(void)bt_command(HCI_LE_SET_SCAN_ENABLE, le_off, sizeof(le_off), NULL, NULL, BCM_LINK_TIMEOUT_MS, true);
	} else {
		say("bt: scan: the LE scan not started\n");
	}
	bt_port->link.event = NULL;
	say("bt: scan: %u devices (%u BR/EDR, %u LE), %u reports, %u receive errors\n", nseen, classic, nseen - classic,
	    nreports, bt_errors());
	for (unsigned i = 0; i < nseen; i++) {
		char a[BCM_LINK_ADDR_TEXT];

		if (bt_port->link.say_no_address) {
			say("bt:   %s rssi %d, %u heard\n", seen[i].le ? "LE" : "BR/EDR", seen[i].rssi == 127 ? 0 : seen[i].rssi,
			    seen[i].hits);
			continue;
		}
		(void)bcm_link_addr_text(&bt_port->link, seen[i].addr, a);
		if (seen[i].le) {
			say("bt:   %s LE %s rssi %d, %u heard \"%s\"\n", a, seen[i].addr_type ? "random" : "public",
			    seen[i].rssi == 127 ? 0 : seen[i].rssi, seen[i].hits, seen[i].name);
		} else {
			say("bt:   %s BR/EDR class %06x rssi %d \"%s\"\n", a, seen[i].cod, seen[i].rssi == 127 ? 0 : seen[i].rssi,
			    seen[i].name);
		}
	}
}
