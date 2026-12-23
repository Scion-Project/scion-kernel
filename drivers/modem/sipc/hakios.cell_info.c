// SPDX-License-Identifier: MIT-0
/*
 * hakios.cell_info.c: kern.hakios.cp.info and .addr, the modem's state for user space (hakios.cell_info.h). The names, flags
 * and text are what scion-celld and the status bar's library were written against with the Galaxy S9's modem.
 */
#include <libkern/libkern.h>
#include <sys/errno.h>
#include <sys/kauth.h>
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/hakios.xnu.h>
#include "hakios.cell_info.h"

SYSCTL_DECL(_kern_hakios);
SYSCTL_NODE(_kern_hakios, OID_AUTO, cp, CTLFLAG_RW | CTLFLAG_LOCKED, 0, "the phone's cellular modem (the Galaxy S9's cp=N, the Pixel 10's s5400=N)");

static void (*asked)(struct cell_view *);

void
hakios_cell_info_from(void (*view)(struct cell_view *))
{
	asked = view;
}

static void
look(struct cell_view *v)
{
	bzero(v, sizeof(*v));
	if (asked != NULL) {
		asked(v);
	}
}

static int
cp_info_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	struct cell_view v;
	char line[200];

	look(&v);
	snprintf(line, sizeof(line), "stage=%u state=%u reg=%d tech=%d bars=%d dbm=%d oper=%s sim=%d phone=%d data=%d used=%llu "
	    "budget=%llu gen=%u", v.stage, v.state, v.reg, v.tech, v.bars, v.dbm, v.oper[0] != 0 ? v.oper : "-", v.sim, v.phone,
	    v.data ? 1 : 0, v.used, v.budget, v.gen);
	bzero(&v, sizeof(v));
	return SYSCTL_OUT(req, line, strlen(line) + 1);
}

static int
cp_addr_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	struct cell_view v;
	char line[64] = "";

	if (req->newptr != USER_ADDR_NULL) {
		return EPERM;
	}
	if (!kauth_cred_issuser(kauth_cred_get())) {
		return EPERM;
	}
	look(&v);
	if (v.data && v.address) {
		snprintf(line, sizeof(line), "%u.%u.%u.%u %u.%u.%u.%u %u.%u.%u.%u", v.ip4[0], v.ip4[1], v.ip4[2], v.ip4[3],
		    v.dns4[0], v.dns4[1], v.dns4[2], v.dns4[3], v.dns4b[0], v.dns4b[1], v.dns4b[2], v.dns4b[3]);
	}
	int e = SYSCTL_OUT(req, line, strlen(line) + 1);
	bzero(line, sizeof(line));
	bzero(&v, sizeof(v));
	return e;
}

SYSCTL_PROC(_kern_hakios_cp, OID_AUTO, info, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, cp_info_sysctl, "A",
    "the modem's state for user space: registration, technology, bars, dBm, operator code, SIM, phone state, data");
SYSCTL_PROC(_kern_hakios_cp, OID_AUTO, addr, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, cp_addr_sysctl, "A",
    "the data context's address and DNS servers (root only; empty without one)");
