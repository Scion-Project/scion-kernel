/* SPDX-License-Identifier: MIT-0 */
/*
 * The conversation with a Broadcom Bluetooth controller on a serial port, from its reset to its patch and its working rate:
 * the same on every phone, whatever its UART and its power lines are. The phone's half (the "back end") fills in struct
 * bcm_link_ops; this file never touches hardware itself. Plain C with no kernel headers, so that tools/bcm_link_test.c runs
 * it against a simulated controller on a computer (tools/bcm-link-test.sh). hakios.bcm_hci.h has the byte formats.
 *
 *   bcm_link_command()   one command, its Command Complete waited for
 *   bcm_link_identify()  HCI_Reset, Read Local Version, Read Local Name
 *   bcm_link_patch()     Download Minidriver, 50 ms, the .hcd's records one by one, each answered before the next, 250 ms
 *   bcm_link_rate()      the controller, then the UART, to another rate, and an answer at it
 *   bcm_link_address()   the phone's own address given to the controller, and the controller asked for it
 *
 * The sequence is the one of Linux's Broadcom drivers (btbcm.c, hci_bcm.c), read for the facts, not copied: the patch is
 * read through and checked before a byte of it is sent; Launch_RAM may go unanswered, for the controller restarts; 0xFC45
 * puts the controller's UART clock at 48 MHz, which some need above 3 Mbaud and others do not know (clock48_above).
 */
#ifndef _HAKIOS_BCM_LINK_H_
#define _HAKIOS_BCM_LINK_H_

#include <string.h>
#include "hakios.bcm_hci.h"

#define BCM_UPDATE_BAUD         0xFC18  /* two zero bytes, the rate le32 */
#define BCM_UART_CLOCK          0xFC45  /* 1 = 48 MHz */
#define BCM_WRITE_BD_ADDR       0xFC01  /* the address in HCI's order */
#define HCI_READ_BD_ADDR        0x1009

#define BCM_LINK_MINIDRV_MS     50      /* btbcm.c:126 */
#define BCM_LINK_LAUNCH_MS      250     /* btbcm.c:162 */
#define BCM_LINK_TIMEOUT_MS     3000

struct bcm_link_ops {
	int (*log)(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
	int (*getc)(void);                      /* a byte that has come, or -1 */
	bool (*write)(const uint8_t *b, size_t n, uint32_t timeout_ms);
	void (*fifo_reset)(void);               /* what came and was not read is dropped */
	bool (*set_baud)(uint32_t baud);        /* the UART's own rate, once what it is sending has gone */
	void (*state)(char *out, size_t cap);   /* the UART's registers, for the log line of a command nobody answers */
	uint32_t (*errors)(void);               /* receive errors so far */
	void (*sleep_ms)(uint32_t ms);
	uint64_t (*deadline_ms)(uint32_t ms);
	bool (*passed)(uint64_t deadline);
};

struct bcm_link {
	const struct bcm_link_ops *ops;
	uint32_t clock48_above;                 /* 0xFC45 is sent for a rate above this; 0: never */
	const char *chip;                       /* a patch has to name it ("BCM4383"); NULL: any patch is sent */
	bool say_no_address;                    /* no part of any address in a log line; else the last two bytes */
	bool address_required;                  /* the controller is not used with an address that is not the phone's own */
	uint32_t baud;
	struct h4_rx rx;
	bool accept_status;                     /* a Command Status of 0 ends the wait too */
	void (*event)(void *ctx, const uint8_t *event);         /* events nobody waits for, while a scan runs; else NULL */
	void *event_ctx;
};

/*
 * A command, and its Command Complete waited for: true with its status 0 and the return parameters after the status
 * copied out. A Command Status with an error ends it; other events are logged and passed over.
 */
static inline bool
bcm_link_command(struct bcm_link *l, uint16_t opcode, const uint8_t *param, uint8_t plen, uint8_t *ret, uint8_t *retlen,
    uint32_t timeout_ms, bool quiet)
{
	const struct bcm_link_ops *o = l->ops;
	uint8_t pkt[4 + 255];
	size_t n = h4_command(pkt, sizeof(pkt), opcode, param, plen);
	uint64_t until;
	uint32_t junk_before = l->rx.dropped_bytes;
	char state[64] = "";

	h4_rx_reset(&l->rx);
	if (n == 0 || !o->write(pkt, n, timeout_ms)) {
		return false;
	}
	until = o->deadline_ms(timeout_ms);
	while (!o->passed(until)) {
		int c = o->getc();
		uint16_t op;
		uint8_t status, rl;
		const uint8_t *r;

		if (c < 0) {
			o->sleep_ms(1);
			continue;
		}
		if (h4_rx_byte(&l->rx, (uint8_t)c) != H4_RX_EVENT) {
			continue;
		}
		if (hci_command_complete(l->rx.event, &op, &status, &r, &rl) && op == opcode) {
			if (l->rx.dropped_bytes != junk_before) {
				o->log("bt: %u bytes before %04x's answer were not a packet\n", l->rx.dropped_bytes - junk_before, opcode);
			}
			if (status != 0) {
				o->log("bt: command %04x: status %02x\n", opcode, status);
				return false;
			}
			if (ret != NULL) {
				memcpy(ret, r, rl);
				*retlen = rl;
			}
			return true;
		}
		if (hci_command_status(l->rx.event, &op, &status) && op == opcode && status != 0) {
			o->log("bt: command %04x refused: status %02x\n", opcode, status);
			return false;
		}
		if (l->accept_status && hci_command_status(l->rx.event, &op, &status) && op == opcode) {
			return true;
		}
		if (l->event != NULL) {
			l->event(l->event_ctx, l->rx.event);
			continue;
		}
		if (!quiet) {
			o->log("bt: while waiting for %04x: event %02x, %u bytes, passed over\n", opcode, l->rx.event[0], l->rx.event[1]);
		}
	}
	o->state(state, sizeof(state));
	o->log("bt: command %04x: no answer in %u ms (%s, %u bytes not a packet, %u receive errors)\n", opcode, timeout_ms, state,
	    l->rx.dropped_bytes - junk_before, o->errors());
	return false;
}

/* a command whose Command Status says it started (an inquiry) */
static inline bool
bcm_link_start(struct bcm_link *l, uint16_t opcode, const uint8_t *param, uint8_t plen)
{
	bool ok;

	l->accept_status = true;
	ok = bcm_link_command(l, opcode, param, plen, NULL, NULL, BCM_LINK_TIMEOUT_MS, true);
	l->accept_status = false;
	return ok;
}

static inline bool
bcm_link_identify(struct bcm_link *l, const char *when, struct hci_local_version *v)
{
	const struct bcm_link_ops *o = l->ops;
	uint8_t ret[255], rl = 0;
	char name[64];

	o->log("bt: %s: HCI_Reset\n", when);
	if (!bcm_link_command(l, HCI_RESET, NULL, 0, NULL, NULL, BCM_LINK_TIMEOUT_MS, false)) {
		return false;
	}
	o->log("bt: %s: Read Local Version\n", when);
	if (!bcm_link_command(l, HCI_READ_LOCAL_VERSION, NULL, 0, ret, &rl, BCM_LINK_TIMEOUT_MS, false) ||
	    !hci_local_version(ret, rl, v)) {
		return false;
	}
	o->log("bt: %s: HCI version %u revision %04x, LMP version %u subversion %04x, manufacturer %04x%s\n", when, v->hci_ver,
	    v->hci_rev, v->lmp_ver, v->lmp_subver, v->manufacturer,
	    v->manufacturer == BCM_MANUFACTURER ? " (Broadcom)" : " (not Broadcom's 000f)");
	if (bcm_link_command(l, HCI_READ_LOCAL_NAME, NULL, 0, ret, &rl, BCM_LINK_TIMEOUT_MS, false)) {
		hci_local_name(ret, rl, name, sizeof(name));
		o->log("bt: %s: local name \"%s\"\n", when, name);
	}
	return true;
}

/* the patch `data` (the file's name for the log) read through, then sent; the controller runs it afterwards */
static inline bool
bcm_link_patch(struct bcm_link *l, const char *file, const uint8_t *data, uint64_t size)
{
	const struct bcm_link_ops *o = l->ops;
	struct bcm_hcd_info info;
	struct bcm_hcd_record rec;
	size_t off = 0;
	uint32_t sent = 0;
	int r = bcm_hcd_check(data, (size_t)size, &info);

	if (r != BCM_HCD_OK) {
		o->log("bt: 6: %s (%llu bytes) is not a patch to send: %s (after %u records)\n", file, (unsigned long long)size,
		    bcm_hcd_error(r), info.records);
		return false;
	}
	o->log("bt: 6: %s: %llu bytes, %u records: %u Write_RAM (%u bytes), %u other, Launch_RAM at %08x; \"%s\"\n", file,
	    (unsigned long long)size, info.records, info.writes, info.write_bytes, info.others, info.launch_address,
	    info.name[0] ? info.name : "(no description)");
	if (l->chip != NULL && strncmp(info.name, l->chip, strlen(l->chip)) != 0) {
		o->log("bt: 6: THE PATCH DOES NOT SAY IT IS FOR THE %s: not sent\n", l->chip);
		return false;
	}
	o->log("bt: 6: Download Minidriver (fc2e), then %u ms\n", BCM_LINK_MINIDRV_MS);
	if (!bcm_link_command(l, BCM_DOWNLOAD_MINIDRIVER, NULL, 0, NULL, NULL, BCM_LINK_TIMEOUT_MS, false)) {
		return false;
	}
	o->sleep_ms(BCM_LINK_MINIDRV_MS);
	o->log("bt: 6: the records, one by one, each answered before the next\n");
	while (bcm_hcd_next(data, (size_t)size, &off, &rec) == 1) {
		bool last = rec.opcode == BCM_LAUNCH_RAM;

		if (last) {
			o->log("bt: 6: %u records sent; Launch_RAM\n", sent);
		}
		if (!bcm_link_command(l, rec.opcode, rec.param, rec.plen, NULL, NULL, last ? 1000 : BCM_LINK_TIMEOUT_MS, true)) {
			if (!last) {
				o->log("bt: 6: record %u of %u (%04x) failed\n", sent + 1, info.records, rec.opcode);
				return false;
			}
			o->log("bt: 6: Launch_RAM unanswered: the chip may have restarted into the patch without saying so; going on\n");
		}
		sent++;
		if (!last && sent % 100 == 0) {
			o->log("bt: 6: %u of %u\n", sent, info.records);
		}
	}
	o->log("bt: 6: %u ms for the patch to start\n", BCM_LINK_LAUNCH_MS);
	o->sleep_ms(BCM_LINK_LAUNCH_MS);
	o->fifo_reset();
	return true;
}

/* the clock at 48 MHz where it is asked for, then 0xFC18 answered at the old rate, then the UART to the new one */
static inline bool
bcm_link_rate(struct bcm_link *l, uint32_t baud)
{
	const struct bcm_link_ops *o = l->ops;
	uint8_t p[6] = { 0, 0, (uint8_t)baud, (uint8_t)(baud >> 8), (uint8_t)(baud >> 16), (uint8_t)(baud >> 24) };
	uint8_t clock = 1, ret[255], rl = 0;
	struct hci_local_version v;

	if (l->clock48_above != 0 && baud > l->clock48_above) {
		o->log("bt: 7: Write_UART_Clock_Setting (fc45) 48 MHz\n");
		if (!bcm_link_command(l, BCM_UART_CLOCK, &clock, 1, NULL, NULL, BCM_LINK_TIMEOUT_MS, false)) {
			o->log("bt: 7: fc45 not taken (the BCM4347B2 of this module has no such command): going on without it\n");
		}
	}
	o->log("bt: 7: Update_UART_Baud_Rate (fc18) %u, then the UART to it\n", baud);
	if (!bcm_link_command(l, BCM_UPDATE_BAUD, p, sizeof(p), NULL, NULL, BCM_LINK_TIMEOUT_MS, false)) {
		return false;
	}
	if (!o->set_baud(baud)) {
		return false;
	}
	o->sleep_ms(10);
	o->fifo_reset();
	l->baud = baud;
	if (!bcm_link_command(l, HCI_READ_LOCAL_VERSION, NULL, 0, ret, &rl, BCM_LINK_TIMEOUT_MS, false) ||
	    !hci_local_version(ret, rl, &v)) {
		o->log("bt: 7: no answer at %u baud (%u receive errors)\n", baud, o->errors());
		return false;
	}
	o->log("bt: 7: at %u baud, flow control on: Read Local Version answers (LMP subversion %04x, HCI revision %04x)\n",
	    baud, v.lmp_subver, v.hci_rev);
	return true;
}

/* an address for the log: its last two bytes, or nothing of it where no part may be said */
#define BCM_LINK_ADDR_TEXT      20
static inline const char *
bcm_link_addr_text(const struct bcm_link *l, const uint8_t a[6], char out[BCM_LINK_ADDR_TEXT])
{
	static const char digits[] = "0123456789abcdef";

	if (l->say_no_address) {
		memcpy(out, "(not said)", sizeof("(not said)"));
		return out;
	}
	memcpy(out, "..:..:..:..:xx:xx", sizeof("..:..:..:..:xx:xx"));
	out[12] = digits[a[1] >> 4];
	out[13] = digits[a[1] & 15];
	out[15] = digits[a[0] >> 4];
	out[16] = digits[a[0] & 15];
	return out;
}

/*
 * The controller given the phone's own address `want` (HCI's order; NULL: there is none), then asked for the one it has, into
 * `now`. False only where the phone's own is required (address_required) and the controller does not say it has it.
 */
static inline bool
bcm_link_address(struct bcm_link *l, const uint8_t *want, const char *from, uint8_t now[6])
{
	uint8_t ret[255], rl = 0;
	char a[BCM_LINK_ADDR_TEXT];
	bool heard;

	if (want != NULL) {
		bool taken = bcm_link_command(l, BCM_WRITE_BD_ADDR, want, 6, ret, &rl, BCM_LINK_TIMEOUT_MS, false);

		l->ops->log("bt: 7: Write_BD_ADDR (0xFC01) %s from %s%s\n", bcm_link_addr_text(l, want, a), from,
		    taken ? "" : ": not taken; the chip keeps its default");
	}
	heard = bcm_link_command(l, HCI_READ_BD_ADDR, NULL, 0, ret, &rl, BCM_LINK_TIMEOUT_MS, false) && rl >= 6;
	if (heard) {
		memcpy(now, ret, 6);
	}
	if (l->address_required && (want == NULL || !heard || memcmp(now, want, 6) != 0)) {
		l->ops->log("bt: 7: THE CHIP DOES NOT HAVE THE PHONE'S OWN ADDRESS: it is not used\n");
		return false;
	}
	return true;
}

#endif /* _HAKIOS_BCM_LINK_H_ */
