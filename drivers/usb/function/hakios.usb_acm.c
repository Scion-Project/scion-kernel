/* SPDX-License-Identifier: MIT-0 */
/*
 * The serial port's endpoints: the kernel's log out on bulk IN through a ring, the host's lines in on bulk OUT to the
 * console. The descriptors and requests are hakios.usb_acm.h's.
 */
#include <mach/mach_time.h>
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <os/atomic_private.h>
#include <pexpert/pexpert.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/hakios.log.h>

#include "hakios.dwc3.h"
#include "hakios.usb_function.h"
#include "hakios.usb_peers.h"

struct usb_function usb_fn = { .crlf = 1 };

static uint64_t hold_log_until;         /* after a restart: the log waits for the host to open the port, until this time */
static uint64_t hold_open_at;           /* when the host opened the port, while the log is held */
#define HOLD_LOG_SECONDS        10

/* The log's way out: a ring the log fills (under its lock) and the poll empties. */

static void
tap(char c)
{
	uint32_t h = usb_fn.ring_head, t = os_atomic_load(&usb_fn.ring_tail, acquire);

	if (h - t >= RING_SIZE) {
		usb_fn.ring_dropped++;
		return;
	}
	usb_fn.ring[h & (RING_SIZE - 1)] = c;
	os_atomic_store(&usb_fn.ring_head, h + 1, release);
}

static void
history(const char *text, uint32_t len)
{
	for (uint32_t i = 0; i < len; i++) {
		tap(text[i]);
	}
}

bool
usb_acm_ring_alloc(void)
{
	usb_fn.ring = kalloc_data(RING_SIZE, Z_WAITOK | Z_ZERO);
	return usb_fn.ring != NULL;
}

void
usb_acm_log_from_start(void)
{
	(void)loader_log_tap_set(tap, history);
}

/* the log waits, for a while, for the host to have the port open: see usb_acm_pump() */
void
usb_acm_hold_log(void)
{
	uint64_t ns;

	nanoseconds_to_absolutetime((uint64_t)HOLD_LOG_SECONDS * NSEC_PER_SEC, &ns);
	hold_log_until = mach_absolute_time() + ns;
	hold_open_at = 0;
}

void
usb_acm_release_log(void)
{
	hold_log_until = 0;
}

/* The disk's endpoints in a kernel without hakios.usb_disk.c (the Galaxy S9's): there are none. */
__attribute__((weak)) bool
usb_disk_on(void)
{
	return false;
}

__attribute__((weak)) void
usb_disk_up(void)
{
}

__attribute__((weak)) void
usb_disk_down(void)
{
}

__attribute__((weak)) void
usb_disk_pump(void)
{
}

__attribute__((weak)) void
usb_disk_complete(__unused int p)
{
}

/* The storage function in a kernel without hakios.usb_msc.c: there is none. */
__attribute__((weak)) bool
usb_msc_on(void)
{
	return false;
}

__attribute__((weak)) void
usb_msc_up(void)
{
}

__attribute__((weak)) void
usb_msc_down(void)
{
}

__attribute__((weak)) void
usb_msc_pump(void)
{
}

__attribute__((weak)) void
usb_msc_complete(__unused int p)
{
}

#define BULK_EPS                ((1u << PEP_OUT) | (1u << PEP_IN) | (1u << PEP_NOTIFY))

void
usb_acm_down(void)
{
	dwc3_end_xfer(PEP_OUT);
	dwc3_end_xfer(PEP_IN);
	dwc3_end_xfer(PEP_NOTIFY);
	dwc3_ep_disable(BULK_EPS);
	usb_disk_down();
	usb_msc_down();
}

void
usb_acm_up(void)
{
	uint32_t mps = dwc3.high_speed ? USBACM_HS_BULK : USBACM_FS_BULK;

	if (dwc3_ep_config(PEP_OUT, 2, mps, DEPCFG_ACTION_INIT, 0) != 0 || dwc3_ep_config(PEP_IN, 2, mps, DEPCFG_ACTION_INIT, 0) != 0 ||
	    dwc3_ep_config(PEP_NOTIFY, 3, 16, DEPCFG_ACTION_INIT, dwc3.high_speed ? 8 : 0) != 0) {
		say("usb: the bulk endpoints could not be configured\n");
		return;
	}
	dwc3_ep_enable(BULK_EPS);
	usb_disk_up();
	usb_msc_up();
	if (dwc3.steps >= 5) {
		(void)dwc3_start_xfer(PEP_OUT, dwc3.dma_pa + OUT_OFF, mps, TRBCTL_NORMAL);
		usb_acm_pump();
	}
}

void
usb_acm_pump(void)
{
	uint32_t n = 0, lost;
	int phase;

	if (dwc3.steps < 5 || usb_fn.acm.config == 0 || dwc3.pep[PEP_IN].active || (usb_fn.acm.halted & 2)) {
		return;
	}
	if (hold_log_until != 0) {
		/*
		 * A host that opens the port and closes it before reading would lose what was sent meanwhile, so the log waits
		 * until the port has stayed open for 300 ms, or until the hold runs out. A reader that sets the port up (stty)
		 * closes it again before it starts reading.
		 */
		uint64_t now = mach_absolute_time(), ns = 0;

		if (usb_fn.acm.lines & 1) {
			hold_open_at = hold_open_at != 0 ? hold_open_at : now;
			absolutetime_to_nanoseconds(now - hold_open_at, &ns);
		} else {
			hold_open_at = 0;
		}
		if (ns < 300 * NSEC_PER_MSEC && now < hold_log_until) {
			return;
		}
		hold_log_until = 0;
		hold_open_at = 0;
	}
	phase = usb_shot_phase();    /* the camera's thread sets a camshot up (hakios_usb_picture) */
	if (phase == SHOT_PREP) {
		return;                 /* a picture being set up: the log waits for it */
	}
	if (phase != SHOT_OFF) {
		n = usb_shot_fill();
		if (n != 0) {
			(void)dwc3_start_xfer(PEP_IN, dwc3.dma_pa + IN_OFF, n, TRBCTL_NORMAL);
		}
		return;
	}
	lost = os_atomic_xchg(&usb_fn.ring_dropped, 0, relaxed);
	if (lost != 0) {
		n = (uint32_t)snprintf((char *)(uintptr_t)(dwc3.dma + IN_OFF), 64, "\r\n[usb: %u bytes of the log lost]\r\n", lost);
	}
	uint32_t t = usb_fn.ring_tail, h = os_atomic_load(&usb_fn.ring_head, acquire);
	while (t != h && n + 2 <= IN_CHUNK) {
		char c = usb_fn.ring[t & (RING_SIZE - 1)];

		if (c == '\n' && usb_fn.crlf) {
			dwc3.dma[IN_OFF + n++] = '\r';
		}
		dwc3.dma[IN_OFF + n++] = (uint8_t)c;
		t++;
	}
	os_atomic_store(&usb_fn.ring_tail, t, release);
	if (n != 0) {
		(void)dwc3_start_xfer(PEP_IN, dwc3.dma_pa + IN_OFF, n, TRBCTL_NORMAL);
	}
}

void
usb_acm_complete(int p)
{
	uint32_t done = dwc3_xfer_done(p);

	if (p == PEP_IN) {
		usb_fn.n_in += done;
		usb_acm_pump();
	} else if (p == PEP_OUT) {
		usb_fn.n_out += done;
		for (uint32_t i = 0; i < done; i++) {
			if (usbacm_line_feed(&usb_fn.cline, dwc3.dma[OUT_OFF + i])) {
				usb_console_line(usb_fn.cline.line);
			}
		}
		if (usb_fn.acm.config != 0 && !(usb_fn.acm.halted & 1)) {
			(void)dwc3_start_xfer(PEP_OUT, dwc3.dma_pa + OUT_OFF, dwc3.high_speed ? USBACM_HS_BULK : USBACM_FS_BULK, TRBCTL_NORMAL);
		}
	}
}
