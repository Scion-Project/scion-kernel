/* SPDX-License-Identifier: MIT-0 */
/*
 * Endpoint 0: a control transfer's phases on the DWC3 (one transfer at a time), and what a request's answer changes. The
 * requests themselves (USB 2.0 chapter 9 and CDC's) are the function's, in plain C: hakios.usb_acm.h's usbacm_setup().
 * Facts (no code): the phases as in ep0.c (39-1160) of Samsung's kernel fork
 * for the Galaxy S9 (Scion-Project/android_kernel_samsung_exynos9810, lineage-24.0, e5906667068e), GPL-2.0.
 */
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/hakios.log.h>

#include "hakios.dwc3_internal.h"
#include "hakios.usb_function.h"

static bool ep0_in, ep0_three;          /* the data stage's direction; a data stage there was */
static uint16_t ep0_out_len;
static int ep0_status_pep = -1, ep0_notready_pep = -1;
static uint64_t n_clear_busy;

void
dwc3_ep0_start(void)
{
	dwc3.ep0_state = EP0_SETUP;
	ep0_status_pep = -1;
	ep0_notready_pep = -1;
	if (dwc3_start_xfer(0, dwc3.dma_pa + EP0_OFF, 8, TRBCTL_CONTROL_SETUP) != 0) {
		dwc3.ep0_state = EP0_IDLE;
	}
}

static void
ep0_stall(void)
{
	dwc3.n_stalls++;
	(void)dwc3_depcmd(0, CMD_SETSTALL, 0, 0, 0, NULL);
	dwc3_ep0_start();
}

static void
ep0_try_status(void)
{
	if (dwc3.ep0_state != EP0_STATUS_WAIT || ep0_notready_pep != ep0_status_pep) {
		return;
	}
	dwc3.ep0_state = EP0_STATUS;
	if (dwc3_start_xfer(ep0_status_pep, dwc3.dma_pa + EP0_OFF, 0, ep0_three ? TRBCTL_CONTROL_STATUS3 : TRBCTL_CONTROL_STATUS2) != 0) {
		ep0_stall();
	}
}

static void
apply(const struct usbacm_reply *r)
{
	if (r->effects & USBACM_EFF_ADDRESS) {
		wr(DCFG, (rd(DCFG) & ~DCFG_DEVADDR_MASK) | DCFG_DEVADDR(r->value));    /* before the status stage (ep0.c:553) */
		say("usb: address %u\n", r->value);
		dwc3_set_state(r->value ? "address" : "default");
	}
	if (r->effects & USBACM_EFF_CONFIG) {
		usb_acm_down();
		if (r->value) {
			usb_acm_up();
			dwc3_set_state("configured");
			dwc3_link_configured();
			say("usb: configured (%s speed): /dev/ttyACM* on a Linux host, /dev/cu.usbmodem* on a Mac\n", dwc3.high_speed ? "high" : "full");
			usb_console_configured();
		} else {
			dwc3_set_state("address");
			say("usb: unconfigured\n");
		}
	}
	if (r->effects & (USBACM_EFF_HALT | USBACM_EFF_CLEAR_HALT)) {
		int p = r->ep == USBACM_EP_OUT ? PEP_OUT : r->ep == USBACM_EP_IN ? PEP_IN : r->ep == USBACM_EP_DISK_OUT ? PEP_DISK_OUT :
		    r->ep == USBACM_EP_DISK_IN ? PEP_DISK_IN : PEP_NOTIFY;

		if (r->effects & USBACM_EFF_HALT) {
			dwc3_end_xfer(p);
			(void)dwc3_depcmd(p, CMD_SETSTALL, 0, 0, 0, NULL);
		} else {
			/*
			 * A transfer on the endpoint is ended first, as Linux's __dwc3_gadget_ep_set_halt() does before Clear Stall:
			 * Clear Stall sets the data sequence back to DATA0, and a TRB the controller holds across it can stay
			 * unfinished for ever. For the IN endpoint that would leave pep[PEP_IN].active set, and usb_acm_pump() would send
			 * nothing again until the next configuration: the log stops with the phone still up (the suspect of phone 1's
			 * silent consoles of 12 Dec, right after a shot). What the transfer held is lost, and said so.
			 */
			if (dwc3.pep[p].active) {
				n_clear_busy++;
				say("usb: the host clears ep %u's halt with a transfer on it (%u bytes; %llu times): ended first\n", p,
				    dwc3.pep[p].len, n_clear_busy);
				dwc3_end_xfer(p);
			}
			(void)dwc3_depcmd(p, CMD_CLEARSTALL, 0, 0, 0, NULL);
			if (p == PEP_OUT && dwc3.steps >= 5 && !dwc3.pep[PEP_OUT].active) {
				(void)dwc3_start_xfer(PEP_OUT, dwc3.dma_pa + OUT_OFF, 512, TRBCTL_NORMAL);
			}
		}
	}
	if (r->effects & USBACM_EFF_LINES) {
		say("usb: the host %s the port (DTR %u RTS %u)\n", (usb_fn.acm.lines & 1) ? "opened" : "closed", usb_fn.acm.lines & 1, (usb_fn.acm.lines >> 1) & 1);
	}
}

void
dwc3_ep0_complete(int p)
{
	volatile struct dwc3_trb *t = dwc3_trb_of(p);
	uint32_t sts = TRB_SIZE_TRBSTS(t->size);
	struct usbacm_reply r;
	uint8_t pkt[8];

	switch (dwc3.ep0_state) {
	case EP0_SETUP:
		for (int i = 0; i < 8; i++) {
			pkt[i] = dwc3.dma[EP0_OFF + (uint32_t)i];
		}
		dwc3.n_setups++;
		dwc3.resets_no_setup = 0;
		usbacm_setup(&usb_fn.acm, pkt, &r);
		if (dwc3.say_setups > 0 || dwc3.n_setups % 100 == 0) {
			dwc3.say_setups -= dwc3.say_setups > 0 ? 1 : 0;
			static const char *const what[] = { "stall", "status", "in", "out" };
			say("usb: setup %llu: %02x %02x %02x%02x %02x%02x %02x%02x -> %s %u\n", dwc3.n_setups, pkt[0], pkt[1], pkt[3], pkt[2],
			    pkt[5], pkt[4], pkt[7], pkt[6], what[r.action & 3], r.len);
		}
		apply(&r);
		switch (r.action) {
		case USBACM_STATUS:
			ep0_three = false;
			ep0_status_pep = 1;
			dwc3.ep0_state = EP0_STATUS_WAIT;
			ep0_try_status();
			break;
		case USBACM_IN:
			for (uint32_t i = 0; i < r.len; i++) {
				dwc3.dma[EP0_OFF + i] = r.data[i];
			}
			ep0_in = true;
			ep0_three = true;
			dwc3.ep0_state = EP0_DATA;
			if (dwc3_start_xfer(1, dwc3.dma_pa + EP0_OFF, r.len, TRBCTL_CONTROL_DATA) != 0) {
				ep0_stall();
			}
			break;
		case USBACM_OUT:
			ep0_in = false;
			ep0_three = true;
			ep0_out_len = r.len;
			dwc3.ep0_state = EP0_DATA;
			/* an OUT data stage is received in whole packets (ep0.c __dwc3_ep0_do_control_data) */
			if (dwc3_start_xfer(0, dwc3.dma_pa + EP0_OFF, USBACM_EP0_MPS, TRBCTL_CONTROL_DATA) != 0) {
				ep0_stall();
			}
			break;
		default:
			ep0_stall();
			break;
		}
		break;
	case EP0_DATA:
		if (sts == TRBSTS_SETUP_PENDING) {
			dwc3_ep0_start();
			break;
		}
		if (!ep0_in) {
			uint32_t got = USBACM_EP0_MPS - (t->size & TRB_SIZE_MASK);
			uint8_t data[USBACM_EP0_MPS];

			for (uint32_t i = 0; i < got && i < sizeof(data); i++) {
				data[i] = dwc3.dma[EP0_OFF + i];
			}
			if (usbacm_out_done(&usb_fn.acm, data, MIN(got, (uint32_t)ep0_out_len), &r) == USBACM_STALL) {
				ep0_stall();
				break;
			}
			apply(&r);
		}
		ep0_status_pep = ep0_in ? 0 : 1;
		dwc3.ep0_state = EP0_STATUS_WAIT;
		ep0_try_status();
		break;
	case EP0_STATUS:
		dwc3_ep0_start();
		break;
	default:
		break;
	}
}

void
dwc3_ep0_notready(int p, uint32_t status)
{
	if (status == DEPEVT_STATUS_CONTROL_STATUS) {
		ep0_notready_pep = p;
		ep0_try_status();
	}
}
