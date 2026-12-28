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

/* ---- The KDP debugger bridge (boot #11) ----------------------------------------------------
 * The console's 'kdp' command (hakios.usb_console.c) sets hakios_kdp_mode: from then on this link carries the
 * kernel debugger's raw bytes instead of console lines and log text. The debugger (osfmk/kdp) talks through
 * pal_serial_getc/putc_nocr (osfmk/arm/pal_routines.c), which route here while the mode is on.
 * RX: bulk OUT completions push into kdp_rx; every push happens under dwc3's busy flag (dwc3_events), one
 * producer role at a time, so a plain ring with ordered head/tail is enough - the debugger's thread is the
 * only reader. TX: putc appends to the log ring - empty of log while the mode is on, because tap() drops -
 * and kicks the pump for the first byte of each burst, so a reply never waits for the next tick. Inert
 * unless a command turns it on: without 'kdp', nothing here behaves differently. */

volatile int hakios_kdp_mode = 0;

static unsigned char kdp_rx[RING_SIZE];     /* host -> kernel: the debugger's packets */
static uint32_t kdp_rx_head, kdp_rx_tail;   /* the writer's and the reader's cursors */
static uint32_t kdp_rx_dropped;             /* bytes dropped when the ring was full (a client that lags) */

static void
kdp_rx_push(unsigned char c)
{
	uint32_t h = kdp_rx_head, t = os_atomic_load(&kdp_rx_tail, acquire);

	if (h - t >= RING_SIZE) {
		kdp_rx_dropped++;
		return;
	}
	kdp_rx[h & (RING_SIZE - 1)] = c;
	os_atomic_store(&kdp_rx_head, h + 1, release);
}

void
hakios_kdp_rx_reset(void)
{
	kdp_rx_head = kdp_rx_tail = kdp_rx_dropped = 0;
}

/* one byte for the debugger, or -1 when none is waiting: pulls the controller along while looking */
int
hakios_kdp_getc(void)
{
	for (int i = 0; i < 4; i++) {
		uint32_t t = kdp_rx_tail, h = os_atomic_load(&kdp_rx_head, acquire);

		if (t != h) {
			unsigned char c = kdp_rx[t & (RING_SIZE - 1)];

			os_atomic_store(&kdp_rx_tail, t + 1, release);
			return c;
		}
		if (!dwc3_acm_poll_now()) {
			break;               /* another core holds the controller: the caller polls again */
		}
	}
	return -1;
}

/* one byte from the debugger towards the host: the ring, and a kick when this is its first byte */
void
hakios_kdp_putc_nocr(char c)
{
	uint32_t h = usb_fn.ring_head, t = os_atomic_load(&usb_fn.ring_tail, acquire);
	bool first = h == t;

	if (h - t < RING_SIZE) {
		usb_fn.ring[h & (RING_SIZE - 1)] = c;
		os_atomic_store(&usb_fn.ring_head, h + 1, release);
	}
	if (first) {
		(void)dwc3_acm_poll_now();   /* this byte has to start an IN transfer now */
	}
}

/* The log's way out: a ring the log fills (under its lock) and the poll empties. */

static void
tap(char c)
{
	if (hakios_kdp_mode) {
		usb_fn.ring_dropped++;       /* the debugger's stream owns the wire; the count tells later */
		return;
	}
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
	if (hakios_kdp_mode) {
		/* The debugger's raw stream: no CRLF turning, no lost-log notice, no pictures, no holding. */
		uint32_t t = usb_fn.ring_tail, h = os_atomic_load(&usb_fn.ring_head, acquire);
		uint32_t n = 0;

		while (t != h && n < IN_CHUNK) {
			dwc3.dma[IN_OFF + n++] = (uint8_t)usb_fn.ring[t & (RING_SIZE - 1)];
			t++;
		}
		os_atomic_store(&usb_fn.ring_tail, t, release);
		if (n != 0) {
			(void)dwc3_start_xfer(PEP_IN, dwc3.dma_pa + IN_OFF, n, TRBCTL_NORMAL);
		}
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
		if (hakios_kdp_mode) {
			for (uint32_t i = 0; i < done; i++) {
				kdp_rx_push(dwc3.dma[OUT_OFF + i]);    /* raw bytes for the debugger, not console lines */
			}
		} else {
			for (uint32_t i = 0; i < done; i++) {
				if (usb_devsh_put_left != 0) {
					usb_devsh_put_byte(dwc3.dma[OUT_OFF + i]);     /* a "put": raw bytes, not lines */
				} else if (usbacm_line_feed(&usb_fn.cline, dwc3.dma[OUT_OFF + i])) {
					usb_console_line(usb_fn.cline.line);
				}
			}
		}
		if (usb_fn.acm.config != 0 && !(usb_fn.acm.halted & 1)) {
			(void)dwc3_start_xfer(PEP_OUT, dwc3.dma_pa + OUT_OFF, dwc3.high_speed ? USBACM_HS_BULK : USBACM_FS_BULK, TRBCTL_NORMAL);
		}
	}
}
