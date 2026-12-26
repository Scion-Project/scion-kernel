// SPDX-License-Identifier: MIT-0
/*
 * hakios.shannon_sysctl.c: kern.hakios.cp.state and .go, and what hakios.cell_info.c shows of this modem beside them.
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
#include "hakios.cell_info.h"
#include "hakios.shannon_internal.h"

int cp_go;
int cp_state_out;

SYSCTL_DECL(_kern_hakios_cp);
SYSCTL_INT(_kern_hakios_cp, OID_AUTO, state, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &cp_state_out, 0, "the stage reached (1 looked, 2 loaded and checked, 3 the CP up, 4 the link up), 100 + the stage that failed, 200 stopped");
SYSCTL_INT(_kern_hakios_cp, OID_AUTO, go, CTLFLAG_RW | CTLFLAG_KERN | CTLFLAG_LOCKED, &cp_go, 0, "set: 1 the state printed, 2 the CP stopped, 3 the version asked");

/* kern.hakios.cp.info and .addr (hakios.cell_info.c): this phone's modem as it is now */
void
cell_view(struct cell_view *v)
{
	v->stage = cp.stage;
	v->state = cp.state;
	v->reg = cp.reg_state;
	v->tech = cp.tech;
	v->bars = cp.bars;
	v->dbm = cp.dbm;
	memcpy(v->oper, cp.oper, sizeof(v->oper));
	v->sim = cp.sim_status;
	v->phone = cp.phone_state;
	v->data = pdp.addressed && cp.data_step == 3;
	v->used = pdp.in_bytes + pdp.out_bytes;
	v->budget = (uint64_t)cp.if_kb * 1024;
	v->gen = cp.gen;
	v->address = cp.have4;
	memcpy(v->ip4, cp.ip4, 4);
	memcpy(v->dns4, cp.dns4, 4);
	memcpy(v->dns4b, cp.dns4b, 4);
}

/*
 * kern.hakios.cellular_*: what SpringBoard's status bar reads (userland/src/inject_sb.c, written for the Note9's
 * hakios.mpss.c, which this kernel does not build): registered while either domain says home or roaming (the packet
 * service's domain 1 once the attach profile is set; the other one's state 7 counted as home), the bars, the dBm, the
 * network's name from its operator code (a small table, else the code), the data context up, and the bytes through
 * pdp_ip0 (for the activity indicator: it changes while packets move). Read-only, read from the driver's state.
 */
SYSCTL_DECL(_kern_hakios);

static bool
cell_sb_registered(void)
{
	return cp.ps_reg == 2 || cp.ps_reg == 6 || cp.reg_state == 2 || cp.reg_state == 6;
}

static int
cell_sb_int SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1)
	int v = 0;

	switch (arg2) {
	case 0:                 /* up, registered */
		v = cell_sb_registered() && cp.phone_state != 1 ? 1 : 0;
		break;
	case 1:
		v = cell_sb_registered() ? (cp.bars < 0 ? 0 : cp.bars) : 0;
		break;
	case 2:
		v = cell_sb_registered() ? cp.dbm : 0;
		break;
	case 3:
		v = pdp.addressed && cp.data_step == 3 && !pdp.capped ? 1 : 0;
		break;
	case 4:
		v = cp.tech;
		break;
	}
	return sysctl_handle_int(oidp, &v, 0, req);
}

static int
cell_sb_bytes SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	uint64_t v = pdp.in_bytes + pdp.out_bytes;

	return sysctl_handle_quad(oidp, &v, 0, req);
}

static int
cell_sb_operator SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	static const struct {
		const char *code, *name;
	} names[] = { { "26001", "Plus" }, { "26002", "T-Mobile" }, { "26003", "Orange" }, { "26006", "Play" } };
	char s[24] = "";

	if (cell_sb_registered() && cp.oper[0] != 0) {
		char code[9];

		memcpy(code, cp.oper, sizeof(cp.oper));
		code[8] = 0;
		strlcpy(s, code, sizeof(s));
		for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
			if (strcmp(code, names[i].code) == 0) {
				strlcpy(s, names[i].name, sizeof(s));
			}
		}
	}
	return sysctl_handle_string(oidp, s, sizeof(s), req);
}

/* the serving network's code, MCC then MNC ("26006"), "" when not registered: telephonyd's mobile country and network code */
static int
cell_sb_plmn SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	char s[12] = "";

	if (cell_sb_registered() && cp.oper[0] != 0) {
		memcpy(s, cp.oper, sizeof(cp.oper) < sizeof(s) - 1 ? sizeof(cp.oper) : sizeof(s) - 1);
		for (size_t i = 0; i < sizeof(s); i++) {
			if (s[i] < '0' || s[i] > '9') {
				s[i] = 0;       /* (the CP pads a 2-digit MNC: digits only) */
				break;
			}
		}
	}
	return sysctl_handle_string(oidp, s, sizeof(s), req);
}

SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_plmn, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, cell_sb_plmn, "A",
    "the serving network's MCC and MNC, digits only");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_up, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, cell_sb_int, "I",
    "1: the S9's modem registered, not in low power");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_registered, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, cell_sb_int, "I",
    "1: registered (home or roaming)");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_bars, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 1, cell_sb_int, "I",
    "signal bars");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_dbm, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 2, cell_sb_int, "I",
    "signal, dBm; 0 none");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_data, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 3, cell_sb_int, "I",
    "1: the data context up with an address on pdp_ip0");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_radio, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 4, cell_sb_int, "I",
    "the registration's technology (33: LTE)");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_bytes, CTLTYPE_QUAD | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, cell_sb_bytes, "Q",
    "bytes through pdp_ip0 both ways");
/* Settings' Network Selection: 1 written starts a search; read: 0 never, 1 searching, 2 listed, 3 failed */
static int
cell_net_scan_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	int v = cell_net_scan_state, error = sysctl_handle_int(oidp, &v, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (v != 1) {
		return EINVAL;
	}
	cell_net_scan(&error);
	return error;
}

static int
cell_net_list_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	char s[sizeof(cell_net_list)];

	strlcpy(s, cell_net_list, sizeof(s));
	return sysctl_handle_string(oidp, s, sizeof(s), req);
}

/* read: "auto" or the PLMN chosen, then the CP's result (-1: none yet); written: "auto" or a PLMN of 5 or 6 digits */
static int
cell_net_select_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	char s[24];
	int error;

	snprintf(s, sizeof(s), "%s %d", cell_net_mode, cell_net_select_result);
	error = sysctl_handle_string(oidp, s, sizeof(s), req);
	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	s[sizeof(s) - 1] = 0;
	cell_net_select(s, &error);
	return error;
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_net_scan, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    cell_net_scan_sysctl, "I", "the network search: write 1; 0 never, 1 searching, 2 listed, 3 failed");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_net_list, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    cell_net_list_sysctl, "A", "the networks found: plmn:status:technology, status 1 unknown 2 available 3 current 4 forbidden");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_net_select, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    cell_net_select_sysctl, "A", "the network selection: auto or a PLMN; read with the CP's result");

/* the Mobile Data switch in Settings (telephonyd's kEnableCellularData): 0 takes the data off pdp_ip0, 1 brings it back */
static int
cell_data_on SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	int v = pdp.user_off ? 0 : 1, error = sysctl_handle_int(oidp, &v, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if ((v != 0) == !pdp.user_off) {
		return 0;
	}
	pdp.user_off = v == 0;
	say("cp: mobile data switched %s in Settings: %s\n", v != 0 ? "ON" : "OFF", v != 0 ? "pdp_ip0 gets its address again" :
	    "pdp_ip0's address and route are taken off, nothing goes through");
	return 0;
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_data_on, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    cell_data_on, "I", "the Mobile Data switch: 1 on, 0 off (the data context stays, nothing goes through pdp_ip0)");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_operator, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    cell_sb_operator, "A", "the serving network's name; empty when not registered");

/*
 * Calls, for SpringBoard (inject_sb.c: the ring, the incoming and outgoing call's alert, the missed call) and the Phone
 * application (src/phone_app.m): the state, a generation that changes with it, the other side's number (shown on this
 * phone's screen only; the kernel never logs it), and two writes: a number to dial, 1 to end the call.
 */
static int
cell_call_int SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1)
	int v = 0;

	if (cp.link) {
		v = arg2 == 0 ? (int)cp.call_state : (int)cp.call_gen;
	} else if (arg2 == 1) {
		v = (int)cp.call_gen + 1000000;         /* (the modem gone: a change, state 0) */
	}
	return sysctl_handle_int(oidp, &v, 0, req);
}

static int
cell_call_caller SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	char s[48] = "";

	if (cp.link && cp.call_state != 0) {
		strlcpy(s, cp.caller, sizeof(s));
	}
	return sysctl_handle_string(oidp, s, sizeof(s), req);
}

static int
cell_call_dial SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	char s[96] = "";
	int error = sysctl_handle_string(oidp, s, sizeof(s), req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	s[sizeof(s) - 1] = 0;
	cell_dial(s, &error);
	return error;
}

static int
cell_call_hangup SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	int v = 0, error = sysctl_handle_int(oidp, &v, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL || v != 1) {
		return error;
	}
	cell_hangup(&error);
	return error;
}

/* the call's volume, 0 to 100, from SpringBoard's volume keys while a call is on: ABOX's driver applies it (weak: no ABOX) */
extern void hakios_abox_call_volume(int pct) __attribute__((weak));
static int cell_call_volume_pct = -1;

static int
cell_call_volume SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	int v = cell_call_volume_pct, error = sysctl_handle_int(oidp, &v, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (v < 0 || v > 100) {
		return EINVAL;
	}
	cell_call_volume_pct = v;
	if (hakios_abox_call_volume != NULL) {
		hakios_abox_call_volume(v);
	}
	return 0;
}

SYSCTL_PROC(_kern_hakios, OID_AUTO, call_volume, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    cell_call_volume, "I", "the call's volume, 0 to 100 (SpringBoard's volume keys)");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_call, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, cell_call_int, "I",
    "the call: 0 none, 1 dialling, 2 alerting, 3 active, 4 ringing here, 5 other");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_call_gen, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 1, cell_call_int, "I",
    "changes with the call's state or number");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_caller, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, cell_call_caller,
    "A", "the other side's number while a call is on (this phone's screen only)");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_dial, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    cell_call_dial, "A", "write a number: it is dialled (no emergency numbers)");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_hangup, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    cell_call_hangup, "I", "write 1: the call is ended (or an incoming one refused)");

static int
cell_call_answer SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	int v = 0, error = sysctl_handle_int(oidp, &v, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL || v != 1) {
		return error;
	}
	cell_answer(&error);
	return error;
}

extern void hakios_abox_dtmf(int key) __attribute__((weak));

static int
cell_call_dtmf SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	int v = 0, error = sysctl_handle_int(oidp, &v, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	cell_dtmf(v, &error);
	if (error == 0 && hakios_abox_dtmf != NULL) {
		hakios_abox_dtmf(v);    /* the tone heard here too */
	}
	return error;
}

/* the call screen's "wycisz" and "głośnik": the codec's microphone muted, the bottom (loud) amplifier on (weak: no audio) */
extern void hakios_cs47l93_mic_mute(int on) __attribute__((weak));
extern void hakios_max98512_receiver(int on) __attribute__((weak));
static int cell_call_mute_on, cell_call_speaker_on;

static int
cell_call_switch SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1)
	int *at = arg2 == 0 ? &cell_call_mute_on : &cell_call_speaker_on;
	int v = *at, error = sysctl_handle_int(oidp, &v, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if ((v != 0 && v != 1) || cp.call_state == 0) {
		return EINVAL;          /* (only in a call: the earpiece-alone setting is the call's, ABOX's driver undoes it) */
	}
	*at = v;
	if (arg2 == 0 && hakios_cs47l93_mic_mute != NULL) {
		hakios_cs47l93_mic_mute(v);
	} else if (arg2 == 1 && hakios_max98512_receiver != NULL) {
		hakios_max98512_receiver(v ? 2 : 1);     /* (2: the loudspeaker, louder; 1: the earpiece alone) */
	}
	return 0;
}

SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_answer, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    cell_call_answer, "I", "write 1: the ringing call is answered");
SYSCTL_PROC(_kern_hakios, OID_AUTO, call_dtmf, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    cell_call_dtmf, "I", "write a key's character (0-9 * #): its tone starts; 0: it stops");
SYSCTL_PROC(_kern_hakios, OID_AUTO, call_mute, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 0,
    cell_call_switch, "I", "1: the microphone muted in the call; 0: on");
SYSCTL_PROC(_kern_hakios, OID_AUTO, call_speaker, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_ANYBODY | CTLFLAG_LOCKED, NULL, 1,
    cell_call_switch, "I", "1: the call on the loudspeaker; 0: the earpiece");

/* The CP's SMS group (0x04): its last message as "index type seen length:hex...", "" when none came yet: for the
 * console's smsctl, to learn the group (telephonyd reads the texts from cellular_sms_inbox). The bytes of a message
 * are a person's number and text, so they are kept here and not on the console log, and the handler itself lets no
 * one but root read them -- the flags alone do not: without CTLFLAG_ANYBODY the kernel asks proc_suser only of
 * writes. Read without a lock, as the others of these are: the worst of it is a message's bytes from two messages. */
static int
cell_sms_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	char s[3 * sizeof(cp.sms_pdu) + 40];
	size_t off = 0;
	uint32_t j;

	if (!kauth_cred_issuser(kauth_cred_get())) {
		return EPERM;
	}
	s[0] = 0;
	if (cp.sms_seen != 0) {
		off += (size_t) snprintf(s + off, sizeof(s) - off, "%u %u %u %u:", cp.sms_index, cp.sms_type, cp.sms_seen,
		    cp.sms_len);
		for (j = 0; j < cp.sms_len && off < sizeof(s) - 3; j++) {
			off += (size_t) snprintf(s + off, sizeof(s) - off, "%02x", cp.sms_pdu[j]);
		}
	}
	return sysctl_handle_string(oidp, s, sizeof(s), req);
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_sms, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    cell_sms_sysctl, "A", "the CP's last SMS group (0x04) message: index type seen length:hex (empty: none yet)");

/* The texts that came (cp.sms_box, hakios.shannon_internal.h), one at a time, for telephonyd: write the number of the
 * last one it has, read the oldest one after it as "number cut length:hex" (cut 1: not whole), "" when there is none.
 * Root only, by the handler's own check -- the flags alone do not make it so: without CTLFLAG_ANYBODY the kernel asks
 * proc_suser only of writes, and a text is a person's number and words. A slot rewritten while it is copied is seen
 * by its number changing, and then nothing is given: the reader asks again. */
static int
cell_sms_inbox_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2, oidp)
	char s[2 * sizeof(cp.sms_box[0].pdu) + 32];
	uint8_t pdu[sizeof(cp.sms_box[0].pdu)];
	uint32_t after = 0, best = 0, i, j, len = 0, nbox = (uint32_t) (sizeof(cp.sms_box) / sizeof(cp.sms_box[0]));
	bool cut = false;
	size_t off = 0;
	int error;

	if (!kauth_cred_issuser(kauth_cred_get())) {
		return EPERM;
	}
	if (req->newptr != USER_ADDR_NULL) {
		error = SYSCTL_IN(req, &after, sizeof(after));
		if (error != 0) {
			return error;
		}
	}
	s[0] = 0;
	for (i = 0; i < nbox; i++) {
		uint32_t q = __atomic_load_n(&cp.sms_box[i].seq, __ATOMIC_ACQUIRE);

		if (q > after && (best == 0 || q < best)) {
			best = q;
		}
	}
	for (i = 0; best != 0 && i < nbox; i++) {
		struct shannon_sms *b = &cp.sms_box[i];

		if (__atomic_load_n(&b->seq, __ATOMIC_ACQUIRE) != best) {
			continue;
		}
		len = b->len > sizeof(pdu) ? (uint32_t) sizeof(pdu) : b->len;
		cut = b->cut;
		memcpy(pdu, b->pdu, len);
		if (__atomic_load_n(&b->seq, __ATOMIC_ACQUIRE) == best) {
			off = (size_t) snprintf(s, sizeof(s), "%u %u %u:", best, cut ? 1u : 0u, len);
			for (j = 0; j < len && off < sizeof(s) - 3; j++) {
				off += (size_t) snprintf(s + off, sizeof(s) - off, "%02x", pdu[j]);
			}
		}
		break;
	}
	return SYSCTL_OUT(req, s, strlen(s) + 1);
}
/* A text to send (cp.sms_out, hakios.shannon_internal.h), for telephonyd: write the whole body of 04 01 EXEC (raw
 * bytes, at most 200; EBUSY while the last one still waits for the drain), read "sent noted:hex" (texts handed to the
 * CP, its 04 01 notifications, the last one's first bytes). Root only, by the handler's own check -- its read holds
 * no one's data, yet it stays root-only as the two above are. The body is a person's number and words: it is not
 * logged, only its length. */
static int
cell_sms_send_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2, oidp)
	uint8_t b[sizeof(cp.sms_out)];
	char s[64];
	size_t n, off;
	uint32_t j;
	int error;

	if (!kauth_cred_issuser(kauth_cred_get())) {
		return EPERM;
	}
	if (req->newptr != USER_ADDR_NULL) {
		n = req->newlen;
		if (n < 5 || n > sizeof(b)) {
			return EINVAL;  /* format, more, domain, length, at least one byte */
		}
		error = SYSCTL_IN(req, b, n);
		if (error != 0) {
			return error;
		}
		if (b[3] != n - 4) {
			return EINVAL;  /* the length byte must say what follows it */
		}
		if (__atomic_load_n(&cp.sms_out_n, __ATOMIC_ACQUIRE) != 0) {
			return EBUSY;
		}
		memcpy(cp.sms_out, b, n);
		__atomic_store_n(&cp.sms_out_n, (uint32_t) n, __ATOMIC_RELEASE);
	}
	off = (size_t) snprintf(s, sizeof(s), "%u %u:", cp.sms_out_sent, cp.sms_out_noted);
	for (j = 0; j < cp.sms_out_note_n && off < sizeof(s) - 3; j++) {
		off += (size_t) snprintf(s + off, sizeof(s) - off, "%02x", cp.sms_out_note[j]);
	}
	return SYSCTL_OUT(req, s, strlen(s) + 1);
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_sms_send, CTLTYPE_OPAQUE | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    cell_sms_send_sysctl, "S", "write a 04 01 body to send a text; read \"sent noted:hex\" (the CP's last word)");
/* The SIM's service centre (cp.smsc, hakios.shannon_internal.h), hex as a text's body takes it (its length first);
 * "" until the CP has given it. The operator's address, not a person's. */
static int
cell_smsc_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2, oidp)
	char s[2 * sizeof(cp.smsc) + 1];
	uint32_t j, n = __atomic_load_n(&cp.smsc_n, __ATOMIC_ACQUIRE);

	s[0] = 0;
	for (j = 0; j < n && j < sizeof(cp.smsc); j++) {
		snprintf(s + 2 * j, sizeof(s) - 2 * j, "%02x", cp.smsc[j]);
	}
	return SYSCTL_OUT(req, s, strlen(s) + 1);
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_smsc, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    cell_smsc_sysctl, "A", "the SIM's SMS service centre, hex, its length first (\"\": not known yet)");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_sms_inbox, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    cell_sms_inbox_sysctl, "A", "write the last text's number had, read the next: \"number cut length:hex\" (\"\": none)");
