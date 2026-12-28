/* SPDX-License-Identifier: MIT-0 */
/*
 * The DWC3's event buffer, emptied by the poll: a bus reset, a connection's speed, the end of a transfer, each handed to
 * what it is about (endpoint 0, the function's endpoints).
 * Facts (no code): gadget.c's dwc3_gadget_reset_interrupt (2888) and dwc3_gadget_conndone_interrupt (2998), the
 * events' layout in core.h (1095-1205) of Samsung's kernel fork
 * for the Galaxy S9 (Scion-Project/android_kernel_samsung_exynos9810, lineage-24.0, e5906667068e), GPL-2.0.
 */
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/hakios.log.h>

#include "hakios.dwc3_internal.h"
#include "hakios.usb_function.h"

static void
on_reset(void)
{
	usb_acm_hold_log();
	dwc3.n_resets++;
	dwc3.last_heard = mach_absolute_time();
	dwc3.resets_no_setup++;
	dwc3.resets_no_config++;
	if (dwc3.say_resets > 0) {
		dwc3.say_resets--;
		say("usb: bus reset %llu\n", dwc3.n_resets);
	}
	usb_acm_down();
	for (int p = 2; p < dwc3.npeps; p++) {
		if (p != 4) {
			(void)dwc3_depcmd(p, CMD_CLEARSTALL, 0, 0, 0, NULL);
		}
	}
	wr(DCFG, rd(DCFG) & ~DCFG_DEVADDR_MASK);
	usbacm_reset(&usb_fn.acm);
	dwc3_set_state("default");
	if (dwc3.ep0_state != EP0_SETUP) {
		dwc3_end_xfer(0);
		dwc3_end_xfer(1);
		dwc3_ep0_start();
	}
}

static void
on_connect_done(void)
{
	uint32_t speed = rd(DSTS) & DSTS_CONNECTSPD;

	dwc3.high_speed = speed == 0;
	usb_fn.acm.high_speed = dwc3.high_speed;
	dwc3.connected = true;
	(void)dwc3_ep_config(0, 0, USBACM_EP0_MPS, DEPCFG_ACTION_MODIFY, 0);
	(void)dwc3_ep_config(1, 0, USBACM_EP0_MPS, DEPCFG_ACTION_MODIFY, 0);
	if (dwc3.say_resets > 0 || dwc3.n_resets % 100 == 0) {
		say("usb: connected at %s speed (DSTS %08x)\n", speed == 0 ? "high" : speed == 4 ? "super (unexpected)" : "full", rd(DSTS));
	}
}

void
dwc3_events(void)
{
	uint32_t count = rd(GEVNTCOUNT) & GEVNTCOUNT_MASK;

	while (count >= 4) {
		uint32_t ev = *(volatile uint32_t *)(dwc3.dma + EVT_OFF + dwc3.ev_pos);

		dwc3.ev_pos = (dwc3.ev_pos + 4) % EVT_SIZE;
		count -= 4;
		dwc3.n_events++;
		dwc3.last_ev = ev;
		if (!(ev & 1)) {
			int p = (int)((ev >> 1) & 0x1f);
			uint32_t type = (ev >> 6) & 0xf, status = (ev >> 12) & 0xf;

			if (p < dwc3.npeps && type == DEPEVT_XFERCOMPLETE) {
				dwc3.n_evxc[p]++;    /* msc5: counted here, before the router decides anything */
				dwc3.pep[p].active = false;
				if (p <= 1) {
					dwc3_ep0_complete(p);
				} else if (p >= PEP_DISK_OUT) {
					/* the disk's and the storage function's endpoints are the same two; usb_msc=1 and usb_disk=1 are never on together */
					if (usb_msc_on()) {
						usb_msc_complete(p);
					} else {
						usb_disk_complete(p);
					}
				} else {
					usb_acm_complete(p);
				}
			} else if (p <= 1 && type == DEPEVT_XFERNOTREADY) {
				dwc3_ep0_notready(p, status & 3);
			} else {
				dwc3.n_evev++;          /* msc5: an endpoint event the router does not hand to anyone */
			}
		} else if (((ev >> 1) & 0x7f) == 0) {
			switch ((ev >> 8) & 0xf) {
			case DEVT_DISCONNECT:
				say("usb: disconnected\n");
				dwc3.connected = false;
				usb_acm_down();
				usbacm_reset(&usb_fn.acm);
				dwc3_set_state("waiting");
				break;
			case DEVT_RESET:
				on_reset();
				break;
			case DEVT_CONNECT_DONE:
				on_connect_done();
				break;
			default:
				break;
			}
		}
		wr(GEVNTCOUNT, 4);
	}
}

/* msc5: what the router saw, for the console's `sysctl` — the counters above, counted before any routing decision */
SYSCTL_DECL(_kern_hakios);
SYSCTL_QUAD(_kern_hakios, OID_AUTO, usb_dwc3_evxc6, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN,
    &dwc3.n_evxc[PEP_DISK_OUT], "XFERCOMPLETE events on physical endpoint 6 (the storage function's bulk OUT), counted before routing");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, usb_dwc3_evxc7, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN,
    &dwc3.n_evxc[PEP_DISK_IN], "XFERCOMPLETE events on physical endpoint 7 (the storage function's bulk IN), counted before routing");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, usb_dwc3_evev, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN,
    &dwc3.n_evev, "endpoint events that were not a completion: the router let them pass without a home");
SYSCTL_INT(_kern_hakios, OID_AUTO, usb_dwc3_evlast, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN,
    &dwc3.last_ev, 0, "the last raw event word drained from the buffer");
