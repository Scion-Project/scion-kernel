#include <kern/clock.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include "hakios.bcm_bt_internal.h"

/*
 * bt_trace=N: what goes over com.apple.uart.bluetooth, packet by packet, as the console can take it (N lines a second;
 * the rest counted). One H4 reader for each direction, fed the bytes as they pass, in whatever pieces they come: the
 * type byte, the header (command: opcode and length; ACL: handle and flags, length; SCO: handle, length; event: code
 * and length), then the payload, of which the first bytes are kept for the line. A type byte that is none of the four
 * is said once and the reader looks for the next one (the stream has lost its framing: that is worth seeing).
 */
static uint32_t trace_per_s;
/*
 * Also sysctl kern.hakios.bt_trace (the console's "sysctl kern.hakios.bt_trace=60"): the boot-arg is the last of a long
 * line and the loader cuts what does not fit in the kernel's 607 characters from its end, so it can be lost there.
 */
SYSCTL_DECL(_kern_hakios);
SYSCTL_UINT(_kern_hakios, OID_AUTO, bt_trace, CTLFLAG_RW | CTLFLAG_KERN | CTLFLAG_LOCKED, &trace_per_s, 0,
    "bt=7: H4 packets on com.apple.uart.bluetooth to the console, at most this many lines a second (0: none)");
/* false: no byte of a packet's payload is said, for some of them are addresses (a back end whose link says none) */
static bool say_payload = true;

struct h4_trace {
	const char *dir;                /* "H>" host to chip, "<C" chip to host */
	uint8_t type;                   /* 0: waiting for a type byte */
	uint8_t hdr[4], hlen, hneed;
	uint32_t plen, pgot;
	uint8_t first[16];
	uint32_t junk;
};
struct h4_trace bt_trace_out = { .dir = "H>" }, bt_trace_in = { .dir = "<C" };
static uint64_t trace_window;           /* mach time the current second began */
static uint32_t trace_lines, trace_skipped;

static void
trace_line(struct h4_trace *t)
{
	char line[200];
	uint64_t now = mach_absolute_time(), ns;
	uint32_t keep = t->pgot < sizeof(t->first) ? t->pgot : (uint32_t)sizeof(t->first);
	int at;

	absolutetime_to_nanoseconds(now - trace_window, &ns);
	if (ns >= NSEC_PER_SEC) {
		trace_window = now;
		trace_lines = 0;
	}
	if (trace_lines >= trace_per_s) {
		trace_skipped++;
		return;
	}
	trace_lines++;
	absolutetime_to_nanoseconds(now, &ns);
	at = snprintf(line, sizeof(line), "bt: %llu.%03llu %s ", ns / NSEC_PER_SEC, (ns / NSEC_PER_MSEC) % 1000, t->dir);
	switch (t->type) {
	case 1:
		at += snprintf(line + at, sizeof(line) - at, "cmd %04x", t->hdr[0] | t->hdr[1] << 8);
		break;
	case 2:
		at += snprintf(line + at, sizeof(line) - at, "acl %03x pb%u", (t->hdr[0] | t->hdr[1] << 8) & 0xfff,
		    (t->hdr[1] >> 4) & 3);
		break;
	case 3:
		at += snprintf(line + at, sizeof(line) - at, "sco %03x", (t->hdr[0] | t->hdr[1] << 8) & 0xfff);
		break;
	default:
		at += snprintf(line + at, sizeof(line) - at, "evt %02x", t->hdr[0]);
		break;
	}
	at += snprintf(line + at, sizeof(line) - at, " len %u:", t->plen);
	for (uint32_t i = 0; i < keep && at < (int)sizeof(line) - 8; i++) {
		/* the address's first four bytes left out of Write_BD_ADDR (FC01) and of Read_BD_ADDR's (1009) reply */
		bool hide = !say_payload ||
		    (t->type == 1 && (t->hdr[0] | t->hdr[1] << 8) == 0xFC01 && i >= 2 && i < 6) || (t->type == 4 &&
		    t->hdr[0] == 0x0E && keep > 3 && (t->first[1] | t->first[2] << 8) == 0x1009 && i >= 6 && i < 10) ||
		    /* and a neighbour's, in an LE advertising report (legacy 02 or extended 0D) or an inquiry result (02, 22, 2F) */
		    (t->type == 4 && t->hdr[0] == 0x3E && ((t->first[0] == 0x02 && i >= 6 && i < 10) || (t->first[0] == 0x0D &&
		    i >= 7 && i < 11))) || (t->type == 4 && (t->hdr[0] == 0x02 || t->hdr[0] == 0x22 || t->hdr[0] == 0x2F) &&
		    i >= 3 && i < 7);

		at += hide ? snprintf(line + at, sizeof(line) - at, " ..") : snprintf(line + at, sizeof(line) - at, " %02x",
		    t->first[i]);
	}
	if (trace_skipped != 0 && at < (int)sizeof(line) - 40) {
		at += snprintf(line + at, sizeof(line) - at, " (%u not shown before)", trace_skipped);
		trace_skipped = 0;
	}
	snprintf(line + at, sizeof(line) - at, "\n");
	(void)say("%s", line);
}

void
bt_trace_bytes(struct h4_trace *t, const uint8_t *b, size_t n)
{
	if (trace_per_s == 0) {
		return;
	}
	for (size_t i = 0; i < n; i++) {
		uint8_t c = b[i];

		if (t->type == 0) {
			if (c < 1 || c > 4) {
				if (t->junk++ == 0) {
					(void)say("bt: %s %02x is not an H4 packet type: the framing is lost; looking for the next\n", t->dir, c);
				}
				continue;
			}
			if (t->junk != 0) {
				(void)say("bt: %s %u bytes not a packet\n", t->dir, t->junk);
				t->junk = 0;
			}
			t->type = c;
			t->hlen = 0;
			t->hneed = c == 1 ? 3 : c == 2 ? 4 : c == 3 ? 3 : 2;
			t->pgot = 0;
			continue;
		}
		if (t->hlen < t->hneed) {
			t->hdr[t->hlen++] = c;
			if (t->hlen < t->hneed) {
				continue;
			}
			t->plen = t->type == 1 ? t->hdr[2] : t->type == 2 ? (uint32_t)(t->hdr[2] | t->hdr[3] << 8) :
			    t->type == 3 ? t->hdr[2] : t->hdr[1];
		} else {
			if (t->pgot < sizeof(t->first)) {
				t->first[t->pgot] = c;
			}
			t->pgot++;
		}
		if (t->hlen == t->hneed && t->pgot == t->plen) {
			trace_line(t);
			t->type = 0;
		}
	}
}

bool
bt_trace_on(void)
{
	return trace_per_s != 0;
}

/* a new client: both readers at a packet's start */
void
bt_trace_restart(void)
{
	bt_trace_out.type = bt_trace_in.type = 0;
	bt_trace_out.junk = bt_trace_in.junk = 0;
}

void
bt_trace_start(bool payload)
{
	say_payload = payload;
	PE_parse_boot_argn("bt_trace", &trace_per_s, sizeof(trace_per_s));
}
