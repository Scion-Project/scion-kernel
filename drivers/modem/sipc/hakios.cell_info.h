/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.cell_info.h: what user space is told of the phone's modem, whichever it is (hakios.cell_info.c): the two texts
 * scion-celld and the status bar's library read (tools/ios27/modem).
 *   kern.hakios.cp.info   one line: the stage, the registration, the technology, bars, dBm, the operator's code, the SIM, data,
 *                         bytes used, and a counter that moves on every change. No identity in it
 *   kern.hakios.cp.addr   root only: "ADDRESS DNS1 DNS2" of the active context, empty without one. Never logged
 */
#ifndef HAKIOS_CELL_INFO_H
#define HAKIOS_CELL_INFO_H

#include <stdbool.h>
#include <stdint.h>

struct cell_view {
	uint32_t stage;                 /* the driver's step, 0: no modem is asked for */
	uint32_t state;                 /* the step reached; 100 and above: over */
	int reg, tech, bars, dbm;
	char oper[8];                   /* the serving network's country and network code, the same for everyone on it */
	int sim, phone;
	bool data;                      /* the context is active and pdp_ip0 has its address */
	uint64_t used, budget;          /* bytes */
	uint32_t gen;
	bool address;                   /* the three below are the context's */
	uint8_t ip4[4], dns4[4], dns4b[4];
};

/* the modem's driver that runs says how it is asked (the last one that called): a phone has one modem */
void hakios_cell_info_from(void (*view)(struct cell_view *view));

#endif /* HAKIOS_CELL_INFO_H */
