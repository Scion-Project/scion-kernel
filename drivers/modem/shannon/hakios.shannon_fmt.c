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

/*
 * The call group: its status notes (0x0205: type, id, a cause, the state: 1 dialling, 3 connected, 4 released, 5
 * connecting, as Samsung IPC's older call status) and the call list's answer (0x0206: the count, then per call type, id,
 * direction (1 made here, 2 from outside), state (1 active, 2 held, 3 dialling, 4 alerting, 5 incoming, 6 waiting),
 * conference, the number's length, one more byte, the number). The number goes to cp.caller only: the phone's own screen
 * shows it (kern.hakios.cellular_caller); nothing logs it.
 */
/* ABOX's driver told a call begins or ends (calliope's SET_MODE IN_CALL / NORMAL: VSS needs it; weak: ABOX may be absent) */
extern void hakios_abox_call(int on) __attribute__((weak));

static bool q_put(uint8_t group, uint8_t index, uint8_t type, const uint8_t *p, uint32_t n);
static void net_list_received(const uint8_t *m, uint32_t n);    /* (Network Selection, below) */
static uint32_t cp_clock_reply = 1;     /* cp_clock=0: SND_CLOCK_CTRL left unanswered */

extern void hakios_cs47l93_mic_mute(int on) __attribute__((weak));

static void
call_set(uint32_t state, const char *number)
{
	if (state != cp.call_state || (number != NULL && strncmp(number, cp.caller, sizeof(cp.caller)) != 0)) {
		say("cp:   THE CALL: state %u -> %u (0 none, 1 dialling, 2 alerting, 3 active, 4 ringing here, 5 other)\n",
		    cp.call_state, state);
		if ((cp.call_state == 0) != (state == 0) && hakios_abox_call != NULL) {
			hakios_abox_call(state != 0);
		}
		cp.call_state = state;
		if (number != NULL) {
			strlcpy(cp.caller, number, sizeof(cp.caller));
		}
		if (state == 0) {
			cp.caller[0] = 0;
			if (hakios_cs47l93_mic_mute != NULL) {
				hakios_cs47l93_mic_mute(0);     /* a muted call's microphone is not left muted for the next */
			}
		}
		cp.call_gen++;
		cp.gen++;
	}
}

static void
call_message(uint8_t index, uint8_t type, const uint8_t *m, uint32_t n)
{
	if (type == 3 && index != 0x16) {
		cp.list_want = true;            /* (0x16: the emergency numbers' list, no call) */
	}
	if (index == 0x05 && type == 3 && n >= 7 + 4) {
		if (m[10] == 4) {
			call_set(0, NULL);
		} else if (m[10] == 3 && cp.call_state != 0) {
			call_set(3, NULL);
		}
	} else if (index == 0x06 && type == 2 && n >= 8) {
		const uint8_t *e = m + 8;
		char number[48];
		uint32_t state, len, j, k = 0;

		if (m[7] == 0 || n < 9 + 6) {
			if (cp.call_state == 1 && now_ms() - cp.dialed_ms < 3000) {
				return;         /* (asked before the CP had taken the dial: seen 25.12) */
			}
			call_set(0, NULL);
			return;
		}
		/*
		 * Each entry 17 bytes for a 9-digit number (seen 25.12, a call made): type, id, 0, direction (1 made here, 2
		 * from outside), state (3 dialling, 4 alerting; 1 active, 2 held, 5 incoming, 6 waiting as Samsung IPC's
		 * list), conference, the number's length, the number
		 */
		e++;
		/* (one more byte before the length: 18 bytes for 9 digits made here, 21 for "+48" and 9 from outside, 25.12) */
		len = e[6];
		for (uint32_t at = 7; at >= 7 && k == 0; at--) {
			for (j = 0; j < len && 9 + at + j < n && k < sizeof(number) - 1; j++) {
				char c = (char)e[at + j];

				if ((c >= '0' && c <= '9') || c == '+' || c == '*' || c == '#') {
					number[k++] = c;
				} else {
					k = 0;
					break;
				}
			}
		}
		number[k] = 0;
		switch (e[3]) {
		case 1: state = 3; break;
		case 3: state = 1; break;
		case 4: state = 2; break;
		case 5: case 6: state = 4; break;
		default: state = 5; break;
		}
		if (e[2] == 2 && state != 3 && state != 5) {
			state = 4;              /* from outside and not yet answered: ringing */
		}
		say("cp:   the call list: %u call(s); the first: direction %u, state %u, a number of %u characters%s\n", m[7], e[2],
		    e[3], k, k == 0 ? " (none read)" : "");
		call_set(state, number);
	}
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
	} else if (group == 0x08 && index == 0x04 && type == 2) {
		net_list_received(m, n);
	} else if (group == 0x08 && index == 0x07 && type == 2) {
		say("cp: THE MODEM ANSWERED THE BAND SELECTION QUESTION (%u bytes): %02x %02x %02x %02x %02x %02x %02x %02x\n",
		    n - 7, n > 7 ? m[7] : 0, n > 8 ? m[8] : 0, n > 9 ? m[9] : 0, n > 10 ? m[10] : 0, n > 11 ? m[11] : 0,
		    n > 12 ? m[12] : 0, n > 13 ? m[13] : 0, n > 14 ? m[14] : 0);
	} else if (group == 0x80 && n >= 7 + 5) {
		/* the general response: which request it answers and a 16-bit result */
		say("cp:   a general response to group %#x number %#x type %#x: result %#x\n", m[7], m[8], m[9],
		    (uint32_t)(m[10] | m[11] << 8));
		if (m[7] == 0x08 && m[8] == 0x04 && (m[10] | m[11] << 8) != 0x8000) {
			cell_net_scan_state = 3;
			say("cp:   THE NETWORK SEARCH FAILED (result %#x)\n", (uint32_t)(m[10] | m[11] << 8));
		} else if (m[7] == 0x08 && m[8] == 0x02) {
			cell_net_select_result = m[10] | m[11] << 8;
			say("cp:   the network selection's result: %#x\n", (uint32_t)cell_net_select_result);
		}
		if (m[7] == 0x0d && cp.data_step != 0 && cp.data_result < 0 && m[3] == cp.data_seq) {
			cp.data_result = m[10] | m[11] << 8;
		}
	} else if (group == 0x0d && index == 0x10 && n >= 7 + 2) {
		/* the data call's status: context, state, then a cause: state words, no identity */
		cp.data_notes++;
		say("cp:   DATA CALL STATUS: context %u, state %u, then %02x %02x %02x %02x %02x %02x %02x (of %u)\n", m[7], m[8],
		    n > 9 ? m[9] : 0, n > 10 ? m[10] : 0, n > 11 ? m[11] : 0, n > 12 ? m[12] : 0, n > 13 ? m[13] : 0,
		    n > 14 ? m[14] : 0, n > 15 ? m[15] : 0, n - 7);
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
		if (shannon_gq == 1 && index != 0x04 && index != 0x09) {       /* (those two may carry an address or a name) */
			char hx[3 * 32 + 1];
			uint32_t k, o = 0;

			for (k = 7; k < n && k < 7 + 32; k++) {
				o += (uint32_t)snprintf(hx + o, sizeof(hx) - o, " %02x", m[k]);
			}
			hx[o] = 0;
			say("cp:   GPRS %#x type %#x (%u bytes):%s%s\n", index, type, n - 7, hx, n > 7 + 32 ? " ..." : "");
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
		 * the registration state: technology, domain, state. The states are 3GPP 27.007's +CREG plus one: 1 none, 2 home,
		 * 3 searching, 4 refused (logged as emergency only before), 5 unknown, 6 roaming, and on LTE 7 home and 8 roaming
		 * "registered for SMS only on E-UTRAN" (+CREG 6, 7: no voice fallback, data as usual). 7 and 8 count as 2 and 6
		 * (seen 25.12 on an SM-G960F on Play, 260-06: technology 33, state 7, with the serving network and signal). The
		 * cell's numbers after them are not logged.
		 */
		uint8_t raw = m[9], st = raw == 7 ? 2 : raw == 8 ? 6 : raw;

		/*
		 * The S9's own RIL (IpcProtocol41::IpcRxNetRegState) reads byte 10 as the network's reject cause and maps the
		 * states 1 none, 2 home, 3 searching, 4 denied, 5 unknown, 6 roaming, 7 UNKNOWN (not registered; with ePDG 6),
		 * 8 none, 9 denied, 10 unknown: 7 is limited service, not "SMS only". 7 still lets stage 6 run (diagnosis).
		 */
		say("cp:   REGISTRATION: technology %u, domain %u, state %u (%s), reject cause %u (%u bytes)\n", m[7], m[8], raw,
		    raw == 1 ? "none" : raw == 2 ? "HOME" : raw == 3 ? "SEARCHING" : raw == 4 ? "DENIED" : raw == 5 ? "unknown" :
		    raw == 6 ? "ROAMING" : raw == 7 ? "UNKNOWN to the RIL: limited service (counted as HOME here)" :
		    raw == 8 ? "none" : raw == 9 ? "DENIED" : raw == 10 ? "unknown" : "?", n > 10 ? m[10] : 0, n - 7);
		if (st != (uint8_t)cp.reg_state) {
			cp.reg_changes++;
		}
		if ((st == 2 || st == 6) != (cp.reg_state == 2 || cp.reg_state == 6)) {
			cp.lost_ms = (st == 2 || st == 6) ? 0 : now_ms();
		}
		cp.reg_state = st;
		if (m[8] == 1) {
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
	} else if (group == 0x02 || group == 0x09 || group == 0x0a) {
		/* the call (0x02), sound (0x09) and misc (0x0a) groups: their first bytes only, never far enough to reach a
		 * number (the call list, 0x0206: its count, then type, id, direction, state, conference, the number's length) */
		char hx[3 * 8 + 1];
		uint32_t k = n - 7 > 8 ? 8 : n - 7, o = 0;

		if (group == 0x02 && index == 0x06 && k > 7) {
			k = 7;
		}
		hx[0] = 0;
		for (uint32_t j = 0; j < k; j++) {
			o += (uint32_t)snprintf(hx + o, sizeof(hx) - o, "%02x ", m[7 + j]);
		}
		say("cp:   %s %#x: %s(%u of %u bytes)\n", group == 0x02 ? "CALL" : group == 0x09 ? "SOUND" : "MISC", index, hx,
		    k, n - 7);
		if (group == 0x02) {
			call_message(index, type, m, n);
		}
		if (group == 0x09 && index == 0x09 && type == 3 && cp_clock_reply) {
			/* SND_CLOCK_CTRL from the CP: the call's audio clock wanted. Samsung's RIL (SoundManager::OnClockCtrl)
			 * hands it to the audio HAL, which starts the call's path and answers through IpcTxSndSetClockCtrl;
			 * here the answer at once (EXEC 0x0909, one byte: on) */
			static const uint8_t on = 1;

			say("cp:   SND_CLOCK_CTRL %#x from the CP: answered (IpcTxSndSetClockCtrl 1) %s\n", m[7],
			    q_put(0x09, 0x09, 0x01, &on, 1) ? "queued" : "NOT queued (busy)");
		}
	} else if (group == 0x04) {
		/* The SMS group (what is known of it: hakios.shannon_internal.h). The bytes are a person's number and
		 * text, so they stay out of the console log unless cp_sms=1. */
		char hx[3 * 40 + 1];
		uint32_t k = n - 7, o = 0, shown = shannon_sms != 0 ? k : 0;

		if (shown > (uint32_t) (sizeof(hx) / 3)) {
			shown = (uint32_t) (sizeof(hx) / 3);
		}
		hx[0] = 0;
		for (uint32_t j = 0; j < shown; j++) {
			o += (uint32_t) snprintf(hx + o, sizeof(hx) - o, "%02x ", m[7 + j]);
		}
		if (shannon_sms == 0) {
			o += (uint32_t) snprintf(hx + o, sizeof(hx) - o, "(cp_sms=1 would show them)");
		}
		say("cp:   SMS %#x type %u: %s(%u of %u bytes)\n", index, type, hx, shown, k);
		if (len > 7 && len - 7 > k) {
			/* the length word is the whole message, the frame's bytes from the eighth on (an answer of two bytes says 9, the
			 * SIM's answer of five says 12). So it says more than this frame carried when a message is longer than a ring's
			 * buffer, whose rest cp.more[] keeps and only the file ring reads; a long SMS is likely, so this is said */
			say("cp:   SMS %#x says %u bytes and this frame carries %u: the rest is not read\n", index, len - 7, k);
		}
		cp.sms_seen++;
		cp.sms_index = index;
		cp.sms_type = type;
		cp.sms_len = k > (uint32_t) sizeof(cp.sms_pdu) ? (uint32_t) sizeof(cp.sms_pdu) : k;
		memcpy(cp.sms_pdu, m + 7, cp.sms_len);
		if (index == 0x07 && type == 3 && !cp.sms_ready_answered && !cp.sms_ready_want) {
			/* asked of the drain, not sent here: q_put() has one slot, and the console's "cp" may hold it */
			cp.sms_ready_want = true;
		}
		if (index == 0x07 && type == 3 && !cp.smsc_want && cp.smsc_n == 0) {
			cp.smsc_want = true;            /* the SIM's service centre: asked by the drain */
			cp.smsc_tries = 0;
			cp.smsc_ms = 0;
		}
		if (index == 0x0a && type == 2) {
			/* the answer to GET 04 0a: the service centre's address, its own length first */
			uint8_t l = k >= 1 ? m[7] : 0;

			if (l >= 1 && l <= 11 && k >= (uint32_t) l + 1) {
				memcpy(cp.smsc, m + 7, (size_t) l + 1);
				__atomic_store_n(&cp.smsc_n, (uint32_t) l + 1, __ATOMIC_RELEASE);
				cp.smsc_want = false;
				say("cp:   SMS: the SIM's service centre is known (%u bytes)\n", l + 1u);
			} else {
				say("cp:   SMS: the answer to the service centre's GET is not an address (%u bytes, first %#x)\n", k, l);
			}
		}
		if (index == 0x01 && type == 3) {
			/* the CP's word on a text sent (IpcRxSendMsg): kept for telephonyd, no number in it */
			cp.sms_out_note_n = k < sizeof(cp.sms_out_note) ? k : (uint32_t) sizeof(cp.sms_out_note);
			memcpy(cp.sms_out_note, m + 7, cp.sms_out_note_n);
			cp.sms_out_noted++;
			say("cp:   SMS OUT: the CP's word on a text sent (%u so far, %u bytes)\n", cp.sms_out_noted, k);
		}
		if (index == 0x02 && type == 3 && k >= 6 && m[7] != 2) {
			/* msg_type 1 is the CDMA branch of IpcRxIncomingMsg (no SMSC, another answer): only said */
			say("cp:   SMS IN: a message of msg_type %u, not 3GPP (2): not kept, not answered\n", m[7]);
		}
		if (index == 0x02 && type == 3 && k >= 6 && m[7] == 2) {
			/* a text came (hakios.shannon_internal.h, sms_box): kept for telephonyd, answered by the drain. Only its
			 * length is said: the bytes are a person's number and text */
			uint32_t seq = cp.sms_in + 1, have = k - 6, want = m[12];
			struct shannon_sms *s = &cp.sms_box[seq % (uint32_t) (sizeof(cp.sms_box) / sizeof(cp.sms_box[0]))];

			if (s->seq != 0 && !s->acked) {
				say("cp:   SMS IN: text %u is overwritten before its delivery report went\n", s->seq);
			}
			__atomic_store_n(&s->seq, 0, __ATOMIC_RELEASE);
			s->tpid = m[11];
			s->cut = want > have;
			s->len = (uint16_t) (want < have ? want : have);
			if (s->len > sizeof(s->pdu)) {
				s->len = (uint16_t) sizeof(s->pdu);
				s->cut = true;
			}
			memcpy(s->pdu, m + 13, s->len);
			s->acked = false;
			cp.sms_in = seq;
			__atomic_store_n(&s->seq, seq, __ATOMIC_RELEASE);
			say("cp:   SMS IN: text %u, %u bytes%s: its delivery report waits for the drain\n", seq, s->len,
			    s->cut ? " (NOT whole: the frame carried less than the message said)" : "");
		}
	}
	/* everything else: the header above and the length only (a message may carry an identity) */
}

/*
 * The USB console's "cp" (hakios.usb_console.c): one control message at a time, queued here and sent by the stage
 * loop (fmt_send is the loop's own; the console runs on another thread). A number dialled is never logged: its
 * length only.
 */
static uint8_t q_msg[3 + 200];
static volatile uint32_t q_n;           /* 0 empty, else 3 + the payload's length */

static bool
q_put(uint8_t group, uint8_t index, uint8_t type, const uint8_t *p, uint32_t n)
{
	if (__atomic_load_n(&q_n, __ATOMIC_ACQUIRE) != 0) {
		say("cp: console: the last message has not gone yet: try again\n");
		return false;
	}
	if (n > 200) {
		return false;
	}
	q_msg[0] = group;
	q_msg[1] = index;
	q_msg[2] = type;
	if (n != 0) {
		memcpy(q_msg + 3, p, n);
	}
	__atomic_store_n(&q_n, 3 + n, __ATOMIC_RELEASE);
	return true;
}

void
fmt_queue_drain(void)
{
	uint32_t n = __atomic_load_n(&q_n, __ATOMIC_ACQUIRE);
	uint64_t now = now_ms();

	/* the call list: after a call note, and every 2 s while a call is on (its end, the number, a missed state) */
	if (cp.link && (cp.list_want || (cp.call_state != 0 && now - cp.list_ms > 2000)) && now - cp.list_ms > 300) {
		cp.list_want = false;
		cp.list_ms = now;
		(void)fmt_send(0x02, 0x06, 0x02, NULL, 0);
	}
	/* the CP's SMS entity said it is ready: answer it ONCE (this CP notified 07 again after the console's
	 * answer, and the other Shannon's RIL reading counted 621 notifications a minute when every one was answered) */
	if (cp.sms_ready_want) {
		cp.sms_ready_want = false;
		cp.sms_ready_answered = q_put(0x04, 0x07, 0x03, NULL, 0);
		say("cp:   the CP's SMS entity is ready: the one answer of nothing to its notification 07 %s\n",
		    cp.sms_ready_answered ? "is queued" : "is NOT queued: the slot is taken, so it will not be asked again");
	}
	/* the SIM's service centre (GET 04 0a), once the ready answer has gone; again every 10 s, 5 times at most */
	if (cp.smsc_want && cp.link && cp.sms_ready_answered && n == 0 && (cp.smsc_tries == 0 || now - cp.smsc_ms > 10000)) {
		if (cp.smsc_tries >= 5) {
			cp.smsc_want = false;
			say("cp:   SMS: the CP did not give the service centre in 5 asks: texts cannot be sent\n");
		} else {
			cp.smsc_tries++;
			cp.smsc_ms = now;
			(void)fmt_send(0x04, 0x0a, 0x02, NULL, 0);
		}
	}
	/* the delivery reports of the texts that came: sent from here, the loop's own thread, so not through q_put()'s
	 * single slot (IpcTxDeliveryReport: EXEC {msg_type 2 = 3GPP, u16 cause 0 = received, tpid, 0}; for msg_type 2 the
	 * RIL sends cause 0 when its result argument is 1, "received") */
	for (uint32_t i = 0; i < (uint32_t) (sizeof(cp.sms_box) / sizeof(cp.sms_box[0])); i++) {
		struct shannon_sms *s = &cp.sms_box[i];

		if (cp.link && s->seq != 0 && !s->acked) {
			const uint8_t r[5] = { 0x02, 0x00, 0x00, s->tpid, 0x00 };

			if (fmt_send(0x04, 0x06, 0x01, r, sizeof(r))) {
				s->acked = true;
				cp.sms_acks++;
				say("cp:   SMS IN: text %u answered (delivery report, %u sent so far)\n", s->seq, cp.sms_acks);
			}
		}
	}
	/* a text from telephonyd (kern.hakios.cellular_sms_send): its own slot, so the console's "cp" cannot hold it up */
	{
		uint32_t o = __atomic_load_n(&cp.sms_out_n, __ATOMIC_ACQUIRE);

		if (o != 0 && cp.link) {
			bool ok = fmt_send(0x04, 0x01, 0x01, cp.sms_out, (uint16_t)o);

			if (ok) {
				cp.sms_out_sent++;
			}
			say("cp:   SMS OUT: a text of %u bytes %s (%u sent so far)\n", o, ok ? "handed to the CP" : "NOT sent (no link)",
			    cp.sms_out_sent);
			__atomic_store_n(&cp.sms_out_n, 0, __ATOMIC_RELEASE);
		}
	}
	if (n == 0) {
		return;
	}
	if (!fmt_send(q_msg[0], q_msg[1], q_msg[2], q_msg + 3, (uint16_t)(n - 3))) {
		say("cp: console: the message was NOT sent (no link)\n");
	}
	__atomic_store_n(&q_n, 0, __ATOMIC_RELEASE);
}

static const char *
skip_sp(const char *s)
{
	while (*s == ' ') {
		s++;
	}
	return s;
}

/* a number, decimal or 0x hexadecimal; -1 when there is none */
static long
num_at(const char **sp, int hex_default)
{
	const char *s = skip_sp(*sp);
	long v = 0;
	int base = hex_default ? 16 : 10, any = 0;

	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		base = 16;
		s += 2;
	}
	for (;; s++) {
		int d = *s >= '0' && *s <= '9' ? *s - '0' : base == 16 && *s >= 'a' && *s <= 'f' ? *s - 'a' + 10 :
		    base == 16 && *s >= 'A' && *s <= 'F' ? *s - 'A' + 10 : -1;

		if (d < 0) {
			break;
		}
		v = v * base + d;
		any = 1;
	}
	*sp = s;
	return any ? v : -1;
}

static bool
emergency_number(const char *d)
{
	static const char *const e[] = { "112", "911", "999", "997", "998", "999", "000", "08", "110", "118", "119", "116000" };

	for (unsigned i = 0; i < sizeof(e) / sizeof(e[0]); i++) {
		if (strcmp(d, e[i]) == 0) {
			return true;
		}
	}
	return false;
}

/*
 * A call made (the console's "cp dial", kern.hakios.cellular_dial): the RIL's IpcTxCallOriginate, 0x0201, execute, 92
 * bytes: the call type (0x0100 voice, low byte first), CLIR (0: the network's), the number's length, its prefix (0x11
 * when it starts with '+', else 0x21), the number in ASCII (up to 82). Emergency numbers are refused here: this phone
 * cannot carry such a call's voice yet, and such a call must never depend on it. *error: 0, EINVAL, EPERM, ENXIO, EBUSY.
 */
void
cell_dial(const char *number, int *error)
{
	uint8_t p[92];
	char d[84];
	uint32_t k = 0;
	const char *s;

	*error = 0;
	for (s = skip_sp(number); *s != 0 && k < sizeof(d) - 1; s++) {
		if ((*s >= '0' && *s <= '9') || *s == '*' || *s == '#' || (*s == '+' && k == 0)) {
			d[k++] = *s;
		} else if (*s != ' ' && *s != '-' && *s != '(' && *s != ')' && *s != '\n') {
			break;
		}
	}
	d[k] = 0;
	if (k < 3 || k > 82) {
		*error = EINVAL;
		return;
	}
	if (emergency_number(d[0] == '+' ? d + 1 : d)) {
		say("cp: a call to an emergency number: NOT dialled from here\n");
		*error = EPERM;
		return;
	}
	if (!cp.link) {
		*error = ENXIO;
		return;
	}
	if (cp.call_state != 0) {
		say("cp: a call is on already: no second one dialled\n");
		*error = EBUSY;
		return;
	}
	bzero(p, sizeof(p));
	p[0] = 0x00;
	p[1] = 0x01;
	p[3] = (uint8_t)k;
	p[4] = d[0] == '+' ? 0x11 : 0x21;
	memcpy(p + 5, d, k);
	say("cp: DIALLING a number of %u characters (0x0201, 92 bytes)\n", k);
	if (!q_put(0x02, 0x01, 0x01, p, sizeof(p))) {
		*error = EBUSY;
		return;
	}
	cp.dialed_ms = now_ms();
	call_set(1, d);
}

void
cell_hangup(int *error)
{
	*error = 0;
	if (!cp.link) {
		*error = ENXIO;
		return;
	}
	say("cp: releasing the call (0x0203)\n");
	if (!q_put(0x02, 0x03, 0x01, NULL, 0)) {
		*error = EBUSY;
	}
	cp.list_want = true;
}

/*
 * Settings' Network Selection: the RIL's IpcTxNetGetAvailableNetworks (0x0804, get, no data: the CP searches, which takes
 * up to a few minutes, then answers with the list) and IpcTxNetSetNetSelectionAuto / Manual (0x0802, set, 8 bytes: 2 and
 * 0xFF at the end for automatic; 3, the PLMN in 6 ASCII characters padded with '#', and the network's technology as the
 * list gave it, for manual). Networks' codes are public, not the subscriber's: they are logged.
 */
char cell_net_list[400];
int cell_net_scan_state;
char cell_net_mode[8] = "auto";
int cell_net_select_result = -1;
static struct {
	char plmn[7];
	uint8_t rat;
} net_seen[16];
static uint32_t net_seen_n;

void
cell_net_scan(int *error)
{
	*error = 0;
	if (!cp.link) {
		*error = ENXIO;
		return;
	}
	if (!q_put(0x08, 0x04, 0x02, NULL, 0)) {
		*error = EBUSY;
		return;
	}
	cell_net_scan_state = 1;
	say("cp: NETWORK SEARCH asked (0x0804): the CP looks for the networks around\n");
}

void
cell_net_select(const char *plmn, int *error)
{
	uint8_t d[8] = { 0 };
	size_t n = strlen(plmn);

	*error = 0;
	if (!cp.link) {
		*error = ENXIO;
		return;
	}
	if (strcmp(plmn, "auto") == 0) {
		d[0] = 2;
		d[7] = 0xff;
	} else {
		if (n < 5 || n > 6) {
			*error = EINVAL;
			return;
		}
		for (size_t i = 0; i < n; i++) {
			if (plmn[i] < '0' || plmn[i] > '9') {
				*error = EINVAL;
				return;
			}
		}
		d[0] = 3;
		memset(d + 1, '#', 6);
		memcpy(d + 1, plmn, n);
		d[7] = 0xff;
		/* the network's best technology the list gave: LTE, then UMTS, then GSM (it lists each network once a technology) */
		int rank = 0;

		for (uint32_t i = 0; i < net_seen_n; i++) {
			uint8_t r = net_seen[i].rat;
			int k = (r == 0x21 || r == 0x24) ? 3 : (r == 0x04 || (r >= 0x11 && r <= 0x19)) ? 2 : 1;

			if (strcmp(net_seen[i].plmn, plmn) == 0 && k > rank) {
				rank = k;
				d[7] = r;
			}
		}
	}
	if (!q_put(0x08, 0x02, 0x03, d, sizeof(d))) {
		*error = EBUSY;
		return;
	}
	strlcpy(cell_net_mode, plmn, sizeof(cell_net_mode));
	cell_net_select_result = -1;
	say("cp: NETWORK SELECTION asked (0x0802): %s%s (technology %#x)\n", d[0] == 2 ? "automatic" : "manual, ",
	    d[0] == 2 ? "" : plmn, d[7]);
}

/* the list of networks (0x0804's answer): a count, then 10 bytes each: status, PLMN (6, '#' padded), technology, 2 more */
static void
net_list_received(const uint8_t *m, uint32_t n)
{
	uint32_t count = n > 7 ? m[7] : 0, used = 0;

	cell_net_list[0] = 0;
	net_seen_n = 0;
	for (uint32_t i = 0; i < count && 8 + 10 * (i + 1) <= n; i++) {
		const uint8_t *e = m + 8 + 10 * i;
		char plmn[7] = "", item[24];
		uint32_t k = 0;

		while (k < 6 && e[1 + k] >= '0' && e[1 + k] <= '9') {
			plmn[k] = (char)e[1 + k];
			k++;
		}
		plmn[k] = 0;
		if (k < 5) {
			continue;
		}
		snprintf(item, sizeof(item), "%s:%u:%u ", plmn, e[0], e[7]);
		if (used + strlen(item) < sizeof(cell_net_list)) {
			strlcpy(cell_net_list + used, item, sizeof(cell_net_list) - used);
			used += (uint32_t)strlen(item);
		}
		if (net_seen_n < sizeof(net_seen) / sizeof(net_seen[0])) {
			strlcpy(net_seen[net_seen_n].plmn, plmn, sizeof(net_seen[0].plmn));
			net_seen[net_seen_n].rat = e[7];
			net_seen_n++;
		}
	}
	cell_net_scan_state = 2;
	say("cp: THE NETWORK LIST (%u bytes): %u networks: %s\n", n - 7, count, cell_net_list);
}

/* an incoming call answered (the call screen's "Odbierz"): the RIL's IpcTxCallAnswer, 0x0204, execute, no data */
void
cell_answer(int *error)
{
	*error = 0;
	if (!cp.link) {
		*error = ENXIO;
		return;
	}
	if (cp.call_state != 4) {
		say("cp: answering: no call is ringing (state %u)\n", cp.call_state);
		*error = EINVAL;
		return;
	}
	say("cp: ANSWERING the call (0x0204)\n");
	if (!q_put(0x02, 0x04, 0x01, NULL, 0)) {
		*error = EBUSY;
	}
	cp.list_want = true;
}

/*
 * A keypad tone during a call (the call screen's keypad): Samsung IPC's CALL_CONT_DTMF, 0x0208, set, 2 bytes: 1 start
 * with the key's character, or 2 stop (libsamsung-ipc's layout; the CP's general response to it is logged). tone: one
 * of 0-9 * # to start it, 0 to stop it. Only while a call is active.
 */
void
cell_dtmf(int tone, int *error)
{
	uint8_t p[2] = { 0x02, 0x00 };

	*error = 0;
	if (!cp.link) {
		*error = ENXIO;
		return;
	}
	if (cp.call_state != 3) {
		*error = EINVAL;
		return;
	}
	if (tone != 0) {
		if (!((tone >= '0' && tone <= '9') || tone == '*' || tone == '#')) {
			*error = EINVAL;
			return;
		}
		p[0] = 0x01;
		p[1] = (uint8_t)tone;
	}
	say("cp: a keypad tone %s (0x0208)\n", tone != 0 ? "started" : "stopped");
	if (!q_put(0x02, 0x08, 0x03, p, sizeof(p))) {
		*error = EBUSY;
	}
}

void hakios_shannon_console(const char *arg);
void
hakios_shannon_console(const char *arg)
{
	uint8_t p[200];
	const char *s;
	long v;
	uint32_t n = 0;

	bzero(p, sizeof(p));
	if (!cp.link) {
		say("cp: console: the CP is not up\n");
		return;
	}
	if (strncmp(arg, "tx ", 3) == 0) {
		/* cp tx GROUP INDEX TYPE [BYTES...], all hexadecimal */
		long g, i, t;

		s = arg + 3;
		g = num_at(&s, 1);
		i = num_at(&s, 1);
		t = num_at(&s, 1);
		if (g < 0 || i < 0 || t < 0 || g > 255 || i > 255 || t > 255) {
			say("cp: console: cp tx GROUP INDEX TYPE [BYTES...] (hexadecimal)\n");
			return;
		}
		while (n < sizeof(p) && (v = num_at(&s, 1)) >= 0) {
			p[n++] = (uint8_t)v;
		}
		say("cp: console: group %#lx number %#lx type %#lx, %u bytes queued\n", g, i, t, n);
		(void)q_put((uint8_t)g, (uint8_t)i, (uint8_t)t, p, n);
	} else if (strncmp(arg, "dial ", 5) == 0) {
		int e = 0;

		cell_dial(arg + 5, &e);
		if (e != 0) {
			say("cp: console: cp dial NUMBER: not dialled (error %d)\n", e);
		}
	} else if (strcmp(arg, "answer") == 0) {
		say("cp: console: answering (0x0204)\n");
		(void)q_put(0x02, 0x04, 0x01, NULL, 0);
	} else if (strcmp(arg, "hangup") == 0) {
		int e = 0;

		cell_hangup(&e);
	} else if (strcmp(arg, "list") == 0) {
		(void)q_put(0x02, 0x06, 0x02, NULL, 0);
	} else if (strncmp(arg, "vdp", 3) == 0) {
		/* the RIL's IpcTxSetDeviceCapa: the voice domain preferences, 0x0A2D, SET; with no numbers: asked (GET) */
		long a, b;

		s = arg + 3;
		a = num_at(&s, 0);
		b = num_at(&s, 0);
		if (a < 0) {
			(void)q_put(0x0a, 0x2d, 0x02, NULL, 0);
			return;
		}
		p[0] = (uint8_t)a;
		p[1] = (uint8_t)(b < 0 ? a : b);
		say("cp: console: the voice domain preference %u %u (0x0A2D)\n", p[0], p[1]);
		(void)q_put(0x0a, 0x2d, 0x03, p, 2);
	} else if (strcmp(arg, "iaa") == 0) {
		/* the LTE attach profile again (as cp_iaa=1 sends it): the CP attaches again with it */
		p[0] = 1;
		p[1] = 1;
		p[2] = 2;
		strlcpy((char *)p + 3, cp.apn, 101);
		p[192] = 2;
		say("cp: console: the LTE attach profile again (0x0D14)\n");
		(void)q_put(0x0d, 0x14, 0x03, p, 194);
	} else if (strncmp(arg, "audio ", 6) == 0) {
		/* the RIL's IpcTxSndSetAudioPath (0x0903) */
		long a, b;

		s = arg + 6;
		a = num_at(&s, 0);
		b = num_at(&s, 0);
		if (a < 0) {
			return;
		}
		p[0] = (uint8_t)a;
		p[1] = (uint8_t)(b < 0 ? 0 : b);
		(void)q_put(0x09, 0x03, 0x03, p, 2);
	} else if (strncmp(arg, "mode ", 5) == 0) {
		/* the RIL's IpcTxSndSetAudioMode (0x090D) */
		long a, b;

		s = arg + 5;
		a = num_at(&s, 0);
		b = num_at(&s, 0);
		if (a < 0) {
			return;
		}
		p[0] = (uint8_t)a;
		p[1] = (uint8_t)(b < 0 ? 0 : b);
		(void)q_put(0x09, 0x0d, 0x03, p, 2);
	} else {
		say("cp: console: cp tx G I T [bytes] | dial NUMBER | answer | hangup | list | vdp [A [B]] | iaa | audio A B | "
		    "mode A B\n");
	}
}
