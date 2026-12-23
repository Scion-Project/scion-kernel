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
