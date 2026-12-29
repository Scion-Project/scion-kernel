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
	case 5:                 /* the card, whatever the network */
		v = cp.sim_in ? 1 : 0;
		break;
	case 6:                 /* the packet service's word first: it is the one mobile data goes by */
		v = cp.ps_reg == 2 || cp.ps_reg == 6 ? cp.ps_reg == 6 : cp.reg_state == 6;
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
	} names[] = { { "26001", "Plus" }, { "26002", "T-Mobile" }, { "26003", "Orange" }, { "26006", "Play" }, { "25501", "Vodafone UA" }, { "25502", "Kyivstar" }, { "25503", "Kyivstar" }, { "25504", "Intertelecom" }, { "25506", "lifecell" }, { "25507", "3Mob" }, { "25521", "PEOPLEnet" } };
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
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_sim, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, NULL, 5, cell_sb_int, "I",
    "1: a SIM is in and ready, with or without service");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_roaming, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, NULL, 6, cell_sb_int, "I",
    "1: registered away from home");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_bytes, CTLTYPE_QUAD | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, cell_sb_bytes, "Q",
    "bytes through pdp_ip0 both ways");
/* the Mobile Data switch in Settings (telephonyd's kEnableCellularData): 0 takes the data off pdp_ip0, 1 brings it back.
 * Written by root only, read by anybody */
static int
cell_data_on SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2)
	int v = pdp.user_off ? 0 : 1, error = sysctl_handle_int(oidp, &v, 0, req);

	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (v != 0 && v != 1) {
		return EINVAL;          /* the switch is 1 or 0: anything else is a caller's mistake, not "on" */
	}
	if ((v != 0) == !pdp.user_off) {
		return 0;
	}
	pdp.user_off = v == 0;
	say("cp: mobile data switched %s in Settings: %s\n", v != 0 ? "ON" : "OFF", v != 0 ? "pdp_ip0 gets its address again" :
	    "pdp_ip0's address and route are taken off, nothing goes through");
	return 0;
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_data_on, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    cell_data_on, "I", "the Mobile Data switch: 1 on, 0 off (the data context stays, nothing goes through pdp_ip0)");
SYSCTL_PROC(_kern_hakios, OID_AUTO, cellular_operator, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    cell_sb_operator, "A", "the serving network's name; empty when not registered");
