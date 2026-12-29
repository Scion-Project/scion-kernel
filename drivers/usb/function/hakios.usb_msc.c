/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.usb_msc.c: the file-drop volume on the USB cable -- the computer side of it is Windows' own usbstor.sys,
 * which needs nothing installed. usb_msc=1 gives the device a third interface (hakios.usb_msc.h's descriptors,
 * served by hakios.usb_acm.h's branches): mass storage, Bulk-Only, on the same physical endpoints the boot disk
 * uses (PEP_DISK_OUT/IN), so usb_msc=1 and usb_disk=1 are never on together.
 *
 * The volume is a FAT32's built at start (usbmsc_fat32_format) into memory this file keeps: charging mode shows no
 * media, file-transfer mode shows the volume, and the switch between them is a unit attention, not a
 * re-enumeration. Drops land in that memory; what reads them out and installs them is the userland daemon's
 * business, not this's.
 *
 * One command at a time, driven by the poll's thread alone: hakios.dwc3_event.c hands the endpoints' completions
 * here (usb_msc_complete), hakios.dwc3.c's tick calls usb_msc_pump, and nothing else touches the state. The flow
 * per command: the 31-byte CBW in on bulk OUT, the SCSI command answered by usb_msc_scsi() (hakios.usb_msc.h),
 * the data stage in chunks of MSC_DATA_SIZE through the DMA block, then the 13-byte CSW out on bulk IN.
 *
 * A DWC3 OUT transfer has to have room for whole packets: one armed for a wrapper's 31 bytes never completes, and
 * says nothing (Linux: gadget->quirk_ep_out_aligned_size). So every OUT here is rounded up to a packet.
 *
 * Boot args: usb_msc=1 the function; usb_msc_mb=N its size in mebibytes (64 by default, 64..2048; the memory is
 * pageable, so only what is written costs any); usb_msc_media=1 start in file-transfer mode instead of charging.
 * kern.hakios.usb_msc_media is the switch at run time, usb_msc_data (root) reads the volume, usb_msc_format empties it.
 */
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <libkern/libkern.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <vm/vm_kern.h>
#if __has_include(<vm/vm_kern_xnu.h>)	/* xnu-12377 (ios-27): kmem_alloc and its flags are declared here */
#include <vm/vm_kern_xnu.h>
#endif
#include <vm/memory_types.h>
#include <os/atomic_private.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>

#include "hakios.dwc3.h"
#include "hakios.usb_function.h"
#include "hakios.usb_msc.h"

/* where the wrappers and the data stage lie in the DMA block (hakios.dwc3.h) */
#define MSC_EPS                 ((1u << PEP_DISK_OUT) | (1u << PEP_DISK_IN))

enum msc_run {
	R_IDLE,                       /* nothing configured, or the link went down */
	R_CBW,                        /* waiting for the next Command Block Wrapper */
	R_IN,                         /* the data stage goes out to the computer */
	R_OUT,                        /* the data stage comes in from it */
	R_CSW,                        /* the Command Status Wrapper is on its way out */
};

static struct {
	enum msc_run run;
	struct msc_cbw cbw;
	struct msc_volume vol;
	uint8_t        *img;          /* the volume's sectors; kept across up/down cycles, so drops survive a re-plug */
	uint64_t        img_len;
	struct msc_plan plan;         /* what this command's data stage and status are */
	uint32_t        moved;        /* bytes of the data stage moved so far */
	uint32_t        chunk;        /* bytes of it asked of the transfer under way */
	uint64_t        at;           /* the volume offset the data stage started at */
	bool            from_vol;     /* the data stage is read from the volume, not built in scratch */
	uint8_t         scratch[256]; /* INQUIRY, MODE SENSE, READ CAPACITY and the sense are built here */
	int             want_media;   /* kern.hakios.usb_msc_media: what the chooser (or a boot arg) asks for */
	int             present_shown;/* kern.hakios.usb_msc.present: m.vol.present as an int, for the sysctl's sake */
	bool            up, dead;
	uint64_t        n_cmds, n_bad;
	uint64_t        n_armfail;        /* times arming an endpoint failed: the pump keeps retrying, silently */
	uint64_t        n_ev;             /* completions the router sent here, up or not */
	uint32_t        idle_ticks;       /* pump ticks since an arming that failed */
	uint64_t        n_aborted;        /* transfers ended under a command (a reset recovery): the wait starts over */
	uint64_t        n_wrote;          /* bytes written into the volume */
	int             ejects;           /* times the computer ejected it */
	volatile uint32_t formatting;     /* usb_msc_format is at work: the media stays out */
} m = { .run = R_IDLE };

static int
msc_ram_read(__unused void *ctx, uint64_t offset, uint8_t *to, uint64_t len)
{

	memcpy(to, m.img + offset, (size_t)len);
	return 0;
}

static int
msc_ram_write(__unused void *ctx, uint64_t offset, const uint8_t *from, uint64_t len)
{

	memcpy(m.img + offset, from, (size_t)len);
	return 0;
}

bool
usb_msc_on(void)
{
	static int state = -1;         /* -1 not looked at, 0 off, 1 on, -2 no memory for it */
	uint32_t v = 0, mb = 64, media = 0;

	if (state == -1) {             /* once: this is asked on every event, and a failure stays one */
		if (!PE_parse_boot_argn("usb_msc", &v, sizeof(v)) || v == 0 || usb_disk_on()) {
			state = 0;    /* off, or the boot disk has the endpoints: never both */
		} else {
			uint64_t size;
			vm_offset_t va = 0;

			(void)PE_parse_boot_argn("usb_msc_mb", &mb, sizeof(mb));
			if (mb < 64 || mb > 2048) {
				mb = 64;
			}
			/* pageable: a page nobody wrote costs nothing; half the size is tried when the map has no such room */
			for (;; mb /= 2) {
				size = (uint64_t)mb * 1024 * 1024;
				if (kmem_alloc(kernel_map, &va, size, KMA_PAGEABLE | KMA_ZERO | KMA_DATA,
				    VM_KERN_MEMORY_IOKIT) == KERN_SUCCESS) {
					break;
				}
				if (mb < 128) {
					va = 0;
					break;
				}
			}
			if (va == 0 || !usbmsc_fat32_format((uint8_t *)va, size)) {
				if (va != 0) {
					kmem_free(kernel_map, va, size);
				}
				say("usb msc: %u MB for the volume: no memory, the function stays off\n", mb);
				state = -2;
			} else {
				m.img = (uint8_t *)va;
				m.img_len = size;
				m.vol.ctx = &m;
				m.vol.read = msc_ram_read;
				m.vol.write = msc_ram_write;
				m.vol.blocks = size / USBMSC_BLOCK;
				m.vol.present = false;
				(void)PE_parse_boot_argn("usb_msc_media", &media, sizeof(media));
				m.want_media = media != 0;
				state = 1;
				say("usb msc: the file-drop volume, %u MB FAT32; %s until asked otherwise\n", mb,
				    m.want_media ? "showing files" : "charging");
			}
		}
	}
	return state == 1;
}

/* ---- arming the endpoints: one transfer at a time on each, from the poll's thread ---- */

static uint32_t
msc_mps(void)
{
	return dwc3.high_speed ? USBMSC_HS_BULK : USBMSC_FS_BULK;
}

static void *
dma_at(uint32_t off)
{
	return (void *)(uintptr_t)(dwc3.dma + off);
}

static uint32_t
whole_packets(uint32_t len)
{
	uint32_t mps = msc_mps();

	return (len + mps - 1) / mps * mps;
}

/* wait for the next Command Block Wrapper: thirty-one bytes in on bulk OUT, a short packet in room for a whole one */
static void
arm_cbw(void)
{
	m.idle_ticks = 0;
	if (dwc3_start_xfer(PEP_DISK_OUT, dwc3.dma_pa + MSC_CBW_OFF, whole_packets(31), TRBCTL_NORMAL) != 0) {
		m.n_armfail++;
		m.run = R_IDLE;            /* the pump tries again */
		return;
	}
	m.run = R_CBW;
}

/* the Command Status Wrapper out on bulk IN; the next wrapper is waited for once it has gone */
static void
send_csw(void)
{
	msc_csw_build((uint8_t *)dma_at(MSC_CSW_OFF), m.cbw.tag, m.plan.residue, m.plan.status);
	m.run = dwc3_start_xfer(PEP_DISK_IN, dwc3.dma_pa + MSC_CSW_OFF, 13, TRBCTL_NORMAL) == 0 ? R_CSW : R_IDLE;
}

/* the next piece of a write's data stage, in on bulk OUT */
static void
arm_out(void)
{
	uint32_t left = m.plan.move - m.moved;

	m.chunk = left < MSC_DATA_SIZE ? left : MSC_DATA_SIZE;
	m.run = dwc3_start_xfer(PEP_DISK_OUT, dwc3.dma_pa + MSC_DATA_OFF, whole_packets(m.chunk), TRBCTL_NORMAL) == 0 ? R_OUT : R_IDLE;
}

/* the next piece of a read's data stage, out on bulk IN; an empty packet when there is nothing to send */
static void
send_in(void)
{
	uint32_t left = m.plan.move - m.moved;

	m.chunk = left < MSC_DATA_SIZE ? left : MSC_DATA_SIZE;
	if (m.chunk != 0 && m.from_vol) {
		(void)m.vol.read(m.vol.ctx, m.at + m.moved, (uint8_t *)dma_at(MSC_DATA_OFF), m.chunk);
	}
	m.run = dwc3_start_xfer(PEP_DISK_IN, dwc3.dma_pa + MSC_DATA_OFF, m.chunk, TRBCTL_NORMAL) == 0 ? R_IN : R_IDLE;
}

/* a transfer on bulk OUT ended while a wrapper was waited for: answer it, or say nothing when it is not one */
static void
cbw_ready(uint32_t done)
{
	uint8_t raw[31];
	struct msc_result res;

	memcpy(raw, dma_at(MSC_CBW_OFF), sizeof(raw));
	m.n_cmds++;
	if (done != 31 || !msc_cbw_parse(raw, &m.cbw)) {
		/* not a wrapper, or one for a LUN there is not: the computer's reset recovery follows its own timeout */
		m.n_bad++;
		say("usb msc: %u bytes that are no wrapper (%08x): ignored\n", done, msc_be32(raw));
		arm_cbw();
		return;
	}
	usb_msc_scsi(&m.vol, m.cbw.cdb, m.scratch, sizeof(m.scratch), &res);
	msc_plan(&m.cbw, &res, &m.plan);
	if (m.plan.status == MSC_CSW_PHASE) {
		m.n_bad++;
	}
	m.moved = 0;
	m.from_vol = m.cbw.cdb[0] == MSC_READ_10;
	m.at = (uint64_t)msc_be32(m.cbw.cdb + 2) * USBMSC_BLOCK;
	if (m.plan.in) {
		if (m.plan.move != 0 && !m.from_vol) {
			memcpy(dma_at(MSC_DATA_OFF), res.data, m.plan.move);
		}
		send_in();
	} else if (m.plan.out) {
		arm_out();
	} else {
		send_csw();
	}
}

/* ---- the controller's completions, from hakios.dwc3_event.c: each starts what follows it ---- */

void
usb_msc_complete(int p)
{
	uint32_t done;

	m.n_ev++;                     /* counted even when down: says whether completions arrive at all */
	if (!m.up) {
		return;
	}
	done = dwc3_xfer_done(p);
	if (p == PEP_DISK_IN) {
		if (m.run == R_CSW) {
			arm_cbw();                 /* the status is with the computer: the next command */
		} else if (m.run == R_IN) {
			m.moved += done;
			if (m.chunk != 0 && m.moved < m.plan.move) {
				send_in();
			} else {
				send_csw();
			}
		}
		return;
	}
	if (p != PEP_DISK_OUT) {
		return;
	}
	if (m.run == R_CBW) {
		cbw_ready(done);
	} else if (m.run == R_OUT) {
		uint32_t got = done < m.chunk ? done : m.chunk;

		if (m.plan.keep && got != 0) {
			(void)m.vol.write(m.vol.ctx, m.at + m.moved, (const uint8_t *)dma_at(MSC_DATA_OFF), got);
			m.n_wrote += got;
		}
		m.moved += got;
		if (got == m.chunk && m.moved < m.plan.move) {
			arm_out();
			return;
		}
		if (m.moved < m.plan.move) {
			m.plan.residue = m.plan.move - m.moved;     /* the computer stopped short of what it announced */
			m.plan.status = MSC_CSW_FAILED;
		}
		send_csw();
	}
}

/* ---- the tick's call: the media switch between commands, and a wait that has to start over ---- */

void
usb_msc_pump(void)
{
	if (!m.up) {
		return;
	}
	if (m.vol.ejected && m.run == R_CBW) {
		m.vol.ejected = false;
		m.want_media = 0;
		m.ejects++;
		say("usb msc: the computer ejected the volume\n");
	}
	/*
	 * The chooser's wish, applied between commands: media came or went. Coming is reported as a unit attention
	 * (0x28/0), going by itself (medium not present): no re-enumeration, the same interface stays bound.
	 */
	if ((m.run == R_CBW || m.run == R_IDLE) && m.vol.present != (m.want_media != 0) &&
	    !os_atomic_load(&m.formatting, acquire)) {
		m.vol.present = m.want_media != 0;
		m.present_shown = m.vol.present;
		if (m.vol.present) {
			msc_attention(&m.vol, MSC_SK_UNIT_ATTENTION, 0x28, 0x00);
		}
		say("usb msc: the volume is now %s\n", m.vol.present ? "showing files" : "charging");
	}
	/*
	 * A wait whose transfer is no longer there: endpoint 0 ended it to clear a halt, which is how a computer's reset
	 * recovery finishes. Every completion arms the next transfer at once, so nothing else looks like this. (A quiet
	 * wait for a wrapper is left alone however long it is: that is an idle disk.)
	 */
	if (((m.run == R_CBW || m.run == R_OUT) && !dwc3.pep[PEP_DISK_OUT].active) ||
	    ((m.run == R_IN || m.run == R_CSW) && !dwc3.pep[PEP_DISK_IN].active)) {
		m.n_aborted++;
		dwc3_end_xfer(PEP_DISK_OUT);
		arm_cbw();
		return;
	}
	if (m.run == R_IDLE && ++m.idle_ticks >= 64) {
		dwc3_end_xfer(PEP_DISK_OUT);
		dwc3_end_xfer(PEP_DISK_IN);
		arm_cbw();
	}
}

/* ---- up and down, as the ACM's own are (hakios.usb_acm.c calls these) ---- */

void
usb_msc_up(void)
{
	if (!usb_msc_on()) {
		return;
	}
	if (dwc3_ep_config(PEP_DISK_OUT, 2, msc_mps(), DEPCFG_ACTION_INIT, 0) != 0 ||
	    dwc3_ep_config(PEP_DISK_IN, 2, msc_mps(), DEPCFG_ACTION_INIT, 0) != 0) {
		say("usb msc: the storage endpoints could not be configured\n");
		return;
	}
	dwc3_ep_enable(MSC_EPS);
	m.up = true;
	/* a fresh enumeration: the media as asked for, and no attention or old failure waiting to be reported */
	m.vol.present = m.want_media != 0 && !os_atomic_load(&m.formatting, acquire);
	m.present_shown = m.vol.present;
	m.vol.ua_key = 0;
	m.vol.ejected = false;
	memset(m.vol.last_sense, 0, sizeof(m.vol.last_sense));
	m.run = R_IDLE;
	arm_cbw();
	say("usb msc: storage up, %s until asked otherwise\n", m.vol.present ? "showing files" : "charging");
}

void
usb_msc_down(void)
{
	if (!m.up) {
		return;
	}
	m.up = false;
	m.run = R_IDLE;
	dwc3_end_xfer(PEP_DISK_OUT);
	dwc3_end_xfer(PEP_DISK_IN);
	dwc3_ep_disable(MSC_EPS);
}

/* ---- what the phone and the tools can see and ask ---- */

SYSCTL_DECL(_kern_hakios);
/* CTLFLAG_KERN: hakdevd on the console reads and sets these from the kernel's own side. The switch is root's (usbdropd):
 * an application must not be able to show the volume to a computer nobody was asked about. */
SYSCTL_INT(_kern_hakios, OID_AUTO, usb_msc_media, CTLFLAG_RD | CTLFLAG_WR | CTLFLAG_LOCKED | CTLFLAG_KERN,
    &m.want_media, 0, "1: the drop volume shows over USB (file transfer), 0: charging only; applied between commands");
SYSCTL_INT(_kern_hakios, OID_AUTO, usb_msc_present, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN,
    &m.present_shown, 0, "media present right now: what the computer sees this very moment");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, usb_msc_cmds, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN,
    &m.n_cmds, "Command Block Wrappers answered");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, usb_msc_bad, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN,
    &m.n_bad, "wrappers refused: no signature, a bad LUN or CDB length, or a phase that did not match");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, usb_msc_armfail, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN,
    &m.n_armfail, "times arming the CBW endpoint failed; the pump retries on every tick");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, usb_msc_events, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN,
    &m.n_ev, "endpoint completions the router sent to the storage function");
SYSCTL_INT(_kern_hakios, OID_AUTO, usb_msc_run, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN,
    &m.run, 0, "the state: 0 idle, 1 waiting for a wrapper, 2 data to the computer, 3 data from it, 4 the status on its way");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, usb_msc_aborted, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN,
    &m.n_aborted, "commands cut off by the computer's reset recovery");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, usb_msc_wrote, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN,
    &m.n_wrote, "bytes the computer wrote into the volume; still for a while: the copying is over");
SYSCTL_INT(_kern_hakios, OID_AUTO, usb_msc_ejects, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN,
    &m.ejects, 0, "times the computer ejected the volume");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, usb_msc_size, CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN,
    &m.img_len, "the volume's size in bytes, 0 without one");

/* the volume's memory against its replacement: the two calls below are the only ones that sleep with it */
static LCK_GRP_DECLARE(msc_grp, "hakios.usb_msc");
static LCK_MTX_DECLARE(msc_mtx, &msc_grp);

/*
 * The volume's bytes, for usbdropd (userland/src/usbdropd.c). Read: the offset (8 bytes) as the new value, as many bytes
 * as the old buffer holds. Write, only while the computer does not have the volume: the offset and the bytes after it.
 */
static int
sysctl_msc_data SYSCTL_HANDLER_ARGS
{
	uint64_t at = 0, len;
	bool write = req->oldptr == USER_ADDR_NULL;
	int error;

#pragma unused(oidp, arg1, arg2)
	if (req->newptr == USER_ADDR_NULL || req->newlen < sizeof(at) || (!write && req->newlen != sizeof(at))) {
		return EINVAL;
	}
	error = SYSCTL_IN(req, &at, sizeof(at));
	if (error != 0) {
		return error;
	}
	len = write ? req->newlen - sizeof(at) : req->oldlen;
	lck_mtx_lock(&msc_mtx);
	if (m.img == NULL) {
		error = ENXIO;
	} else if (at > m.img_len || len > m.img_len - at || len > 1024 * 1024) {
		error = EINVAL;
	} else if (!write) {
		error = SYSCTL_OUT(req, m.img + at, len);
	} else if (m.up && m.vol.present) {
		error = EBUSY;
	} else {
		error = SYSCTL_IN(req, m.img + at, len);
	}
	lck_mtx_unlock(&msc_mtx);
	return error;
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, usb_msc_data, CTLTYPE_OPAQUE | CTLFLAG_RW | CTLFLAG_LOCKED,
    0, 0, sysctl_msc_data, "S", "the volume's bytes, up to 1 MB: the offset in and bytes out, or the offset and bytes in; root only");

/* 1 written: an empty volume in new memory, what the old one took given back; only while the computer does not have it */
static int
sysctl_msc_format SYSCTL_HANDLER_ARGS
{
	vm_offset_t va = 0, old;
	int v = 0, error;

#pragma unused(arg1, arg2)
	error = sysctl_handle_int(oidp, &v, 0, req);
	if (error != 0 || req->newptr == USER_ADDR_NULL) {
		return error;
	}
	if (v != 1 || m.img == NULL) {
		return EINVAL;
	}
	lck_mtx_lock(&msc_mtx);
	os_atomic_store(&m.formatting, 1, release);
	IOSleep(20);                    /* a poll that had looked at the flag before is through by now */
	if (m.up && m.vol.present) {
		error = EBUSY;
	} else if (kmem_alloc(kernel_map, &va, m.img_len, KMA_PAGEABLE | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		error = ENOMEM;
	} else {
		(void)usbmsc_fat32_format((uint8_t *)va, m.img_len);
		old = (vm_offset_t)m.img;
		m.img = (uint8_t *)va;
		kmem_free(kernel_map, old, m.img_len);
	}
	os_atomic_store(&m.formatting, 0, release);
	lck_mtx_unlock(&msc_mtx);
	return error;
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, usb_msc_format, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED,
    0, 0, sysctl_msc_format, "I", "1: empty the volume (refused while the computer sees it); root only");
