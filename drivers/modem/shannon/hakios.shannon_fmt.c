// SPDX-License-Identifier: MIT-0
/*
 * hakios.shannon_fmt.c: the CP's control messages (channel 235): sent, asked, and the ones it sends read into the modem's
 * state (phone state, SIM, registration, signal, the data context's status and address).
 * Part of the Galaxy S9's modem driver; hakios.shannon.c's head comment says what it does and why.
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/hakios.input.h>
#include <sys/hakios.log.h>
#include <sys/hakios.physmap.h>
#include <sys/kauth.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/hakios.xnu.h>
#include <net/kpi_interface.h>
#include "hakios.shannon_internal.h"

/* one control message to the CP: the group, the number in it, the type (2: "get") */
bool
fmt_send(uint8_t group, uint8_t index, uint8_t type, const uint8_t *data, uint16_t n)
{
	uint8_t frame[256];
	uint32_t frame_n;

	if (!cp.link || n > sizeof(frame) - 11) {       /* (cp.link is set before INIT_END is sent) */
		return false;
	}
	frame_n = sipc5_fmt_frame(frame, ++cp.mseq, group, index, type, data, n);
	say("cp: sent to the CP on channel 235: group %#x number %#x type %#x, sequence %u, %u bytes of data\n", group, index,
	    type, cp.mseq, n);
	/* while the CP has not taken INIT_END the frame only waits in the ring: the "data" message would replace
	 * INIT_END in the one message word (the watch loop tells the CP once it has) */
	return ring_send(1, frame, frame_n, cp.link_acked, 0);
}

/* the phone state asked for: 1 low power (bytes 01 00), 2 normal (02 02): Samsung IPC's power group 0x01, number
 * 0x07, "execute": what Android's RIL sends when airplane mode is switched on and off */
void
ask_phone_state(int state)
{
	static const uint8_t low[2] = { 0x01, 0x00 }, normal[2] = { 0x02, 0x02 };

	(void)fmt_send(0x01, 0x07, 0x01, state == 2 ? normal : low, 2);
}

/* the band selection asked for (network group 0x08, number 7, "get", no data): what bands the modem is set to use.
 * It sets nothing and carries no identity; its answer is logged as its length and first bytes. */
void
ask_bands(void)
{
	(void)fmt_send(0x08, 0x07, 0x02, NULL, 0);
}

/* the modem's software version asked for: Samsung IPC's "MISC" group (0x0A), number 1, "get", one byte 0xFF.
 * It sets nothing. (Number 3 of the same group is the serial number: never asked.) */
void
ask_version(void)
{
	static const uint8_t all = 0xff;

	(void)fmt_send(0x0a, 0x01, 0x02, &all, 1);
}

void
print_text(const char *what, const uint8_t *p, uint32_t n)
{
	char text[65];
	uint32_t k = 0;

	for (uint32_t i = 0; i < n && k < sizeof(text) - 1 && p[i] != 0; i++) {
		text[k++] = (p[i] >= 0x20 && p[i] < 0x7f) ? (char)p[i] : '.';
	}
	text[k] = 0;
	say("cp:   %s \"%s\"\n", what, text);
}

void
fmt_received(const uint8_t *m, uint32_t n)
{
	uint16_t len;
	uint8_t group, index, type;

	if (n < 7) {
		say("cp: from the CP on channel 235: %u bytes, too short for a message\n", n);
		return;
	}
	memcpy(&len, m, 2);
	group = m[4];
	index = m[5];
	type = m[6];
	cp.fmt_messages++;
	say("cp: from the CP on channel 235: group %#x number %#x type %#x (%s), its sequence %u answering ours %u, %u "
	    "bytes of data (its length word %u)\n", group, index, type, type == 1 ? "indication" : type == 2 ? "response" :
	    type == 3 ? "notification" : "?", m[2], m[3], n - 7, len);
	if (group == 0x0a && index == 0x01 && type == 2 && n >= 7 + 64) {
		/* the version answer: text fields of 32 bytes: software, hardware, calibration date (no identity in them) */
		say("cp: THE MODEM ANSWERED THE VERSION QUESTION (%u bytes):\n", n - 7);
		print_text("software version", m + 7 + 1, 32);
		if (n >= 7 + 1 + 64) {
			print_text("hardware version", m + 7 + 33, 32);
		}
		if (n >= 7 + 1 + 96) {
			print_text("calibration date", m + 7 + 65, 32);
		}
		cp.version_answered = true;
	} else if (group == 0x08 && index == 0x07 && type == 2) {
		say("cp: THE MODEM ANSWERED THE BAND SELECTION QUESTION (%u bytes): %02x %02x %02x %02x %02x %02x %02x %02x\n",
		    n - 7, n > 7 ? m[7] : 0, n > 8 ? m[8] : 0, n > 9 ? m[9] : 0, n > 10 ? m[10] : 0, n > 11 ? m[11] : 0,
		    n > 12 ? m[12] : 0, n > 13 ? m[13] : 0, n > 14 ? m[14] : 0);
	} else if (group == 0x80 && n >= 7 + 5) {
		/* the general response: which request it answers and a 16-bit result */
		say("cp:   a general response to group %#x number %#x type %#x: result %#x\n", m[7], m[8], m[9],
		    (uint32_t)(m[10] | m[11] << 8));
		if (m[7] == 0x0d && cp.data_step != 0 && cp.data_result < 0 && m[3] == cp.data_seq) {
			cp.data_result = m[10] | m[11] << 8;
		}
	} else if (group == 0x0d && index == 0x10 && n >= 7 + 2) {
		/* the data call's status: context, state, then a cause: state words, no identity */
		cp.data_notes++;
		say("cp:   DATA CALL STATUS: context %u, state %u, then %02x %02x %02x (of %u)\n", m[7], m[8], n > 9 ? m[9] : 0,
		    n > 10 ? m[10] : 0, n > 11 ? m[11] : 0, n - 7);
	} else if (group == 0x0d && index == 0x09 && n >= 7 + 4) {
		/* the context's address configuration: its length, context, flag byte and one octet; the addresses are not
		 * logged */
		cp.data_configs++;
		uint32_t set = 0;

		for (uint32_t k = 0; k < 5 && n >= 7 + 3 + 4 * (k + 1); k++) {
			set |= (m[10 + 4 * k] | m[11 + 4 * k] | m[12 + 4 * k] | m[13 + 4 * k]) != 0 ? 1u << k : 0;
		}
		say("cp:   DATA ADDRESS CONFIGURATION: %u bytes, context %u, flags %#x, the first address' first octet %u (the "
		    "rest is not logged); of the five 4-byte fields after the flags these are set: %#x\n", n - 7, m[7], m[8],
		    m[10], set);
		if (m[7] == DATA_CID && cp.data_step != 0 && n >= 7 + 3 + 8) {
			/* the address and the first DNS server, for stage 7: used only if both look like host addresses */
			memcpy(cp.ip4, m + 10, 4);
			memcpy(cp.dns4, m + 14, 4);
			if (n >= 7 + 3 + 12) {
				memcpy(cp.dns4b, m + 18, 4);
			}
			cp.gen++;
			cp.have4 = shannon_ipv4_host(cp.ip4) && shannon_ipv4_host(cp.dns4);
			if (!cp.ping_given) {
				memcpy(cp.ping4, cp.dns4, 4);
			}
		}
	} else if (group == 0x0d) {
		cp.data_notes++;
		if (shannon_gq == 1) {
			/* cp_gq=1: the first bytes only, never far enough to reach an address or a name */
			say("cp:   GPRS %#x type %#x (%u bytes): %02x %02x %02x %02x\n", index, type, n - 7, n > 7 ? m[7] : 0,
			    n > 8 ? m[8] : 0, n > 9 ? m[9] : 0, n > 10 ? m[10] : 0);
		}
	} else if (group == 0x01 && index == 0x07 && n >= 7 + 1) {
		/* the phone state: 1 low power (the radio off), 2 normal */
		cp.phone_state = m[7];
		say("cp:   PHONE STATE %u (%s)\n", m[7], m[7] == 1 ? "low power mode: the radio is off" : m[7] == 2 ?
		    "NORMAL: the radio may be on" : "not a value this driver knows");
		if (m[7] != 1 && (!cp.normal_asked || cp.back_asked)) {
			say("cp:   the CP is not in low power mode: it is stopped now\n");
			cp.stop = true;
		}
	} else if (group == 0x01 && n <= 7 + 8) {
		/* power group: short state words, no identity */
		say("cp:   power group data: %02x %02x %02x %02x (of %u)\n", n > 7 ? m[7] : 0, n > 8 ? m[8] : 0, n > 9 ? m[9] : 0,
		    n > 10 ? m[10] : 0, n - 7);
	} else if (group == 0x05 && (index == 0x01 || index == 0x07) && n <= 7 + 2) {
		/* the SIM's status (number 1: 0x00 initialising, 0x80 no card, 0x82 ready, 0x83 phone book ready, 1-8 a lock)
		 * and the card's type (number 7): no identity in either */
		say("cp:   SIM %s: %02x %02x (of %u)\n", index == 1 ? "status" : "card type", n > 7 ? m[7] : 0, n > 8 ? m[8] : 0,
		    n - 7);
		if (index == 1 && n > 7) {
			cp.sim_status = m[7];
			if (m[7] == 0x82 || m[7] == 0x83) {
				cp.sim_in = true;
			} else if (m[7] != 0) {         /* (0, initialising, comes between two "ready"s when the radio goes on) */
				cp.sim_in = false;
			}
			cp.sim_ms = now_ms();
		}
	} else if (group == 0x05 && index == 0x05 && type == 2 && cp.sim_asked && n >= 7 + 3) {
		/* the answer to our one SIM file read (EF_AD): the card's two status words, the length, and of the data only
		 * how many digits the network code has (its fourth byte's low half) */
		uint32_t got = m[9];

		say("cp: THE SIM FILE READ WAS ANSWERED (EF_AD): status words %02x %02x, %u bytes of data; the network code's "
		    "digits: %u\n", m[7], m[8], got, got >= 4 && n >= 7 + 3 + 4 ? m[13] & 0xfu : 0);
	} else if (group == 0x08 && index == 0x05 && n >= 7 + 3) {
		/*
		 * the registration state: technology, domain, state, then the network's reject cause. The state is 3GPP 27.007's
		 * +CREG stat plus one: 1 none, 2 home, 3 searching, 4 denied, 5 unknown, 6 roaming, 7 registered for SMS only
		 * (home), 8 registered for SMS only (roaming), 9 emergency calls only, 10 and 11 registered with "CSFB not
		 * preferred" (home, roaming). 7 and 8 are registrations, not limited service: the network has the phone and
		 * delivers its texts (on Play, 260-06, LTE, the circuit domain stays at 7 and texts went both ways on 26.12), so
		 * they are counted as home and roaming here. Mobile data does not follow from them: that is the packet service's
		 * own state (domain 1, cp.ps_reg, kept as it came), which stage 6 waits for. The cell's numbers are not logged.
		 */
		uint8_t raw = m[9], st = raw == 7 ? 2 : raw == 8 ? 6 : raw;

		say("cp:   REGISTRATION: technology %u, domain %u, state %u (%s), reject cause %u (%u bytes)\n", m[7], m[8], raw,
		    raw == 1 ? "none" : raw == 2 ? "HOME" : raw == 3 ? "SEARCHING" : raw == 4 ? "DENIED" : raw == 5 ? "unknown" :
		    raw == 6 ? "ROAMING" : raw == 7 ? "HOME, SMS only (counted as HOME)" :
		    raw == 8 ? "ROAMING, SMS only (counted as ROAMING)" : raw == 9 ? "emergency calls only" :
		    raw == 10 ? "HOME, CSFB not preferred" : raw == 11 ? "ROAMING, CSFB not preferred" : "?",
		    n > 10 ? m[10] : 0, n - 7);
		if (st != (uint8_t)cp.reg_state) {
			cp.reg_changes++;
		}
		if ((st == 2 || st == 6) != (cp.reg_state == 2 || cp.reg_state == 6)) {
			cp.lost_ms = (st == 2 || st == 6) ? 0 : now_ms();
		}
		cp.reg_state = st;
		if (m[8] == 1) {
			/* as it came: domain 1 says 7 (SMS only) first and 2 once attached for packets, and stage 6 waits for that 2 */
			cp.ps_reg = raw;
		}
		cp.tech = m[7];
		cp.gen++;
		if ((st == 2 || st == 6) && cp.registered_ms == 0 && cp.normal_asked) {
			cp.registered_ms = now_ms();
			say("cp:   REGISTERED %llu ms after normal mode was asked for\n", cp.registered_ms - cp.normal_ms);
		}
		if (st != 1 && !cp.normal_asked) {
			say("cp:   a registration state other than \"none\" without normal mode asked for: the CP is stopped now\n");
			cp.stop = true;
		}
	} else if (group == 0x08 && index == 0x03 && n >= 7 + 4) {
		/* the serving network: its operator code is the run of 5 or 6 digits in it (the country's and the network's
		 * numbers, the same for every subscriber of that network); nothing else of the message is logged */
		char code[8];
		uint32_t k = shannon_operator_code(m, 7, n, code);

		if (k != 0) {
			strlcpy(cp.oper, code, sizeof(cp.oper));
			cp.gen++;
		}
		say("cp:   SERVING NETWORK: operator code %s (of %u bytes)\n", k != 0 ? code : "not found in it", n - 7);
	} else if (group == 0x07 && (index == 0x01 || index == 0x06) && n >= 7 + 4) {
		/* signal: the display group's icon (number 1) and strength (number 6) words: levels, no identity */
		cp.signals++;
		if (index == 1 && (m[7] & 1) != 0) {
			cp.bars = m[8];         /* the icon's flags (bit 0: the signal's part is valid), then its bars */
		} else if (index == 6) {
			cp.dbm = -(int)m[7];    /* the strength report: minus dBm */
		}
		cp.gen++;
		if (cp.signals <= 6 || cp.signals % 10 == 0) {
			say("cp:   SIGNAL (%s, the %uth): %02x %02x %02x %02x %02x %02x\n", index == 1 ? "icons" : "strength",
			    cp.signals, m[7], m[8], m[9], m[10], n > 11 ? m[11] : 0, n > 12 ? m[12] : 0);
		}
	} else if (group == 0x04) {
		sms_received(index, type, m + 7, n - 7);
	} else if (group == 0x02 || group == 0x09) {
		call_received(group, index, type, m + 7, n - 7);
	}
	/* everything else: the header above and the length only (a message may carry an identity) */
}
