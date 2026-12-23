/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.usb_disk.c: the disk a computer serves over the USB cable (tools/usb-disk.py), read only, as the lower half of the root whose
 * writes stay in memory (hakios.overlay_dev.c): a run of iOS that writes nothing to the phone's storage.
 *
 *   usb_disk=1       the device gets a third interface for it, beside the serial port with the log (hakios.usb_acm.h)
 *   ufs_root=usb     the root is there
 *   ufs_root=loop:NAME   the questions are answered in this kernel, from the partition NAME, so that everything but the cable is tried in
 *                    QEMU, which has no such USB controller
 *   usb_disk_wait=N  how many seconds the start waits for the computer (300); once a root is mounted it waits without end
 *
 * One question at a time, polled: the thread that asks looks at the controller itself (dwc3_poll_now()), for the poll's own 2 ms would be
 * the time of a whole answer. The endpoints are touched only by whoever has the controller (usb_disk_pump() and usb_disk_complete(), from
 * the poll or from the asker's look), and the two sides meet in `state`.
 *
 * NOT RUN on a phone: neither is the USB driver below it.
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <os/atomic_private.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>

#include "hakios.usb_disk.h"
#include "hakios.usb_disk_dev.h"
#include "hakios.overlay_dev.h"
#include "hakios.dwc3.h"
#include "hakios.usb_function.h"

#define ANSWER_NS       (2 * NSEC_PER_SEC)      /* an answer that takes longer is asked for again */
#define QUIET_NS        (100 * NSEC_PER_MSEC)   /* what the computer still sends of an old answer has ended after this */
#define SAY_NS          (10 * NSEC_PER_SEC)

static LCK_GRP_DECLARE(usbd_grp, "hakios.usb_disk");
static LCK_MTX_DECLARE(usbd_mtx, &usbd_grp);    /* one question at a time */
static struct usbd_client client;
static bool mounted;                            /* the root is on it: from here on there is no giving up */

static uint64_t
now_ns(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns;
}

enum { D_IDLE, D_DRAIN, D_ASK, D_SENT, D_DONE, D_LOST };

static struct {
	uint32_t        state;
	bool            up;                     /* the host has configured the device */
	uint32_t        got;                    /* bytes of the answer */
	uint32_t        most;
	uint64_t        moved_at;               /* the last packet of an old answer (D_DRAIN) */
	uint8_t         ask[USBD_HEAD];
	uint32_t        last_number;
	uint32_t        wait_seconds;
} d = { .wait_seconds = 300 };

bool
usb_disk_on(void)
{
	static int on = -1;
	uint32_t v = 0;

	if (on < 0) {
		on = PE_parse_boot_argn("usb_disk", &v, sizeof(v)) && v != 0;
	}
	return on == 1;
}

static uint32_t
disk_mps(void)
{
	return dwc3.high_speed ? USBACM_HS_BULK : USBACM_FS_BULK;
}

/* with the controller held: what the asker wants done with the endpoints */
void
usb_disk_pump(void)
{
	uint32_t state = os_atomic_load(&d.state, acquire), mps = disk_mps();

	if (!d.up) {
		if (state == D_SENT || state == D_DRAIN) {
			os_atomic_store(&d.state, D_LOST, release);
		}
		return;
	}
	if (state == D_DRAIN) {
		if (!dwc3.pep[PEP_DISK_OUT].active) {
			(void)dwc3_start_xfer(PEP_DISK_OUT, dwc3.dma_pa + DISK_ANSWER_OFF, DISK_ANSWER_SIZE, TRBCTL_NORMAL);
		} else if (now_ns() - d.moved_at > QUIET_NS) {
			dwc3_end_xfer(PEP_DISK_OUT);
			dwc3_end_xfer(PEP_DISK_IN);
			state = D_ASK;
			os_atomic_store(&d.state, D_ASK, release);
		}
	}
	if (state == D_ASK) {
		for (uint32_t i = 0; i < USBD_HEAD; i++) {
			dwc3.dma[DISK_ASK_OFF + i] = d.ask[i];
		}
		/* the room for the answer first (whole packets: a shorter answer ends with a short one), then the question */
		if (dwc3_start_xfer(PEP_DISK_OUT, dwc3.dma_pa + DISK_ANSWER_OFF, (d.most + mps - 1) / mps * mps, TRBCTL_NORMAL) != 0 ||
		    dwc3_start_xfer(PEP_DISK_IN, dwc3.dma_pa + DISK_ASK_OFF, USBD_HEAD, TRBCTL_NORMAL) != 0) {
			os_atomic_store(&d.state, D_LOST, release);
			return;
		}
		os_atomic_store(&d.state, D_SENT, release);
	}
}

void
usb_disk_complete(int p)
{
	if (p != PEP_DISK_OUT) {
		return;
	}
	d.moved_at = now_ns();
	if (os_atomic_load(&d.state, acquire) == D_SENT) {
		d.got = dwc3_xfer_done(p);
		os_atomic_store(&d.state, D_DONE, release);
	}
}

#define DISK_EPS        ((1u << PEP_DISK_OUT) | (1u << PEP_DISK_IN))

void
usb_disk_down(void)
{
	if (!d.up) {
		return;
	}
	d.up = false;
	dwc3_end_xfer(PEP_DISK_OUT);
	dwc3_end_xfer(PEP_DISK_IN);
	dwc3_ep_disable(DISK_EPS);
}

void
usb_disk_up(void)
{
	if (!usb_disk_on()) {
		return;
	}
	if (dwc3_ep_config(PEP_DISK_OUT, 2, disk_mps(), DEPCFG_ACTION_INIT, 0) != 0 ||
	    dwc3_ep_config(PEP_DISK_IN, 2, disk_mps(), DEPCFG_ACTION_INIT, 0) != 0) {
		say("usb: the disk's endpoints could not be configured\n");
		return;
	}
	dwc3_ep_enable(DISK_EPS);
	d.up = true;
	say("usb: the disk's endpoints are up: tools/usb-disk.py on the computer answers them\n");
}

/* usbd_client's: the question out, the answer in; waits for the cable as long as it takes */
static int
cable_exchange(__unused void *ctx, const uint8_t ask[USBD_HEAD], uint32_t most, const uint8_t **answer)
{
	uint32_t number = (uint32_t)usbd_get(ask + 4, 4), spins = 0;
	uint64_t start = now_ns(), sent = 0, said = start;

	memcpy(d.ask, ask, USBD_HEAD);
	d.most = most;
	d.moved_at = start;
	/* asked again: something went wrong, and the rest of an old answer may be under way */
	os_atomic_store(&d.state, number == d.last_number ? D_DRAIN : D_ASK, release);
	d.last_number = number;
	for (;;) {
		uint32_t state;
		uint64_t now;

		(void)dwc3_poll_now();
		state = os_atomic_load(&d.state, acquire);
		now = now_ns();
		if (state == D_DONE) {
			os_atomic_store(&d.state, D_IDLE, relaxed);
			*answer = (const uint8_t *)(uintptr_t)(dwc3.dma + DISK_ANSWER_OFF);
			return d.got != 0 ? (int)d.got : 0;
		}
		if (state == D_LOST) {
			d.moved_at = now;
			os_atomic_store(&d.state, D_DRAIN, release);
		}
		if (state == D_SENT) {
			sent = sent != 0 ? sent : now;
			if (now - sent > ANSWER_NS) {
				return 0;       /* the client asks again; the transfers under way end in the drain */
			}
		} else {
			sent = 0;
		}
		if (now - said > SAY_NS) {
			say("usb disk: waiting for the computer (%s, %llu s): tools/usb-disk.py IMAGE\n", d.up ? "the cable is up" : "no host", (now - start) / NSEC_PER_SEC);
			said = now;
		}
		if (!mounted && now - start > (uint64_t)d.wait_seconds * NSEC_PER_SEC) {
			return -1;
		}
		if (++spins < 200) {
			delay(20);      /* a whole answer takes some 4 ms */
		} else {
			IOSleep(1);
		}
	}
}

/* ---- the same without a cable: ufs_root=loop:NAME ---- */

static char loop_part[36];
static uint64_t loop_size;
static uint8_t *loop_answer;

static int
loop_read(uint64_t at, uint8_t *to, uint64_t len)
{
	return hakios_ufs_read_partition(loop_part, at, to, len, NULL);
}

/* every 97th answer is spoiled in one of three ways, so that asking again is tried too */
static int
loop_exchange(__unused void *ctx, const uint8_t ask[USBD_HEAD], __unused uint32_t most, const uint8_t **answer)
{
	static uint32_t n;
	uint32_t len = usbd_answer(loop_size, 0x4c4f4f50, loop_read, ask, loop_answer);

	*answer = loop_answer;
	if (++n % 97 == 0) {
		switch (n / 97 % 3) {
		case 0: return 0;
		case 1: loop_answer[len - 1] ^= 1; break;
		default: loop_answer[5] ^= 1; break;
		}
	}
	return (int)len;
}

/* ---- the disk ---- */

static int
usb_disk_read(uint64_t offset, uint8_t *to, uint64_t len)
{
	int e;

	lck_mtx_lock(&usbd_mtx);
	e = usbd_read(&client, offset, to, len);
	lck_mtx_unlock(&usbd_mtx);
	if (e == -3) {
		say("usb disk: the computer serves ANOTHER IMAGE now: nothing more is read from it\n");
	}
	return e == 0 ? 0 : EIO;
}

static struct ovl_disk usb_disk = { .read = usb_disk_read };

int
usb_disk_find(const char *loop, const struct ovl_disk **disk)
{
	int e;

	if (loop != NULL) {
		strlcpy(loop_part, loop, sizeof(loop_part));
		e = hakios_ufs_read_partition(loop_part, 0, NULL, 0, &loop_size);
		if (e != 0) {
			return e;
		}
		loop_answer = kalloc_data(USBD_HEAD + USBD_MOST, Z_WAITOK);
		client.exchange = loop_exchange;
	} else {
		if (!usb_disk_on()) {
			say("usb disk: ufs_root=usb needs usb_disk=1 and the USB port's driver\n");
			return ENXIO;
		}
		(void)PE_parse_boot_argn("usb_disk_wait", &d.wait_seconds, sizeof(d.wait_seconds));
		say("usb disk: the root is on a computer: tools/usb-disk.py IMAGE there; waiting %u s at most\n", d.wait_seconds);
		client.exchange = cable_exchange;
	}
	lck_mtx_lock(&usbd_mtx);
	e = usbd_hello(&client);
	lck_mtx_unlock(&usbd_mtx);
	if (e != 0) {
		say("usb disk: no image (%d: -1 nobody answered, -2 refused)\n", e);
		return ENXIO;
	}
	mounted = true;
	usb_disk.size = client.size;
	*disk = &usb_disk;
	say("usb disk: an image of %llu MB, %016llx, read only\n", client.size >> 20, client.image);
	return 0;
}

SYSCTL_DECL(_kern_hakios);
SYSCTL_QUAD(_kern_hakios, OID_AUTO, usb_disk_again, CTLFLAG_RD | CTLFLAG_LOCKED, &client.again, "questions to the USB disk asked again");
