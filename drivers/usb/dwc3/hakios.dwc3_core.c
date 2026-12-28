/* SPDX-License-Identifier: MIT-0 */
/*
 * The DWC3 itself: its memory, its reset and set-up as a device with the pull-up off (step 3 of hakios.dwc3.c), the
 * pull-up on (step 4), the controller stopped.
 *
 * Was the controller touched before? On the Galaxy S9 not by UEFI: Silicium's starlte FD has no USB driver
 * (hakios.exynos_usb.c says where that is seen). S-Boot has a download mode and charger detection and may leave it in any
 * state, so step 3 always resets it, and step 2 stops it first if it runs; step 1 says what was found. The reset is the one
 * Linux does on every start (dwc3_core_init: dwc3_soft_reset then dwc3_core_soft_reset, both DCTL CSFTRST).
 *
 * Registers and fields: Samsung's kernel fork for the Galaxy S9 (Scion-Project/android_kernel_samsung_exynos9810,
 * lineage-24.0, e5906667068e), drivers/usb/dwc3/core.h and gadget.h, at the lines given next to each below; the
 * sequences after core.c dwc3_core_init (795-1000), dwc3_soft_reset (350-375), dwc3_core_config (140-253), dwc3_phy_setup
 * (637-765), gadget.c __dwc3_gadget_start (2025-2110), dwc3_gadget_set_ep_config (564-646), dwc3_gadget_start_config
 * (533-562), dwc3_gadget_run_stop (1733-1800), dwc3_gadget_reset_interrupt (2888), dwc3_gadget_conndone_interrupt (2998),
 * ep0.c (the control transfer's phases, 39-1160). GPL-2.0: read for facts only, no code taken. The event and TRB
 * layouts are those of core.h:1095-1205 and 676-710.
 */
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <vm/vm_kern.h>
#if __has_include(<vm/vm_kern_xnu.h>)	/* xnu-12377 (ios-27): kmem_alloc and its flags are declared here */
#include <vm/vm_kern_xnu.h>
#endif
#include <vm/memory_types.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>

#include "hakios.dwc3_internal.h"
#include "hakios.usb_function.h"

void
dwc3_say(const char *when)
{
	say("usb: DWC3 %s: GSNPSID %08x GCTL %08x GSTS %08x GUSB2PHYCFG %08x GUSB3PIPECTL %08x GHWPARAMS0/1/3 %08x %08x %08x\n", when,
	    rd(GSNPSID), rd(GCTL), rd(GSTS), rd(GUSB2PHYCFG), rd(GUSB3PIPECTL), rd(GHWPARAMS0), rd(GHWPARAMS1), rd(GHWPARAMS3));
	say("usb: DWC3 %s: DCFG %08x DCTL %08x (RUN_STOP %u) DSTS %08x (link state %u, halted %u) DEVTEN %08x event buffer %08x%08x size %08x count %08x\n",
	    when, rd(DCFG), rd(DCTL), (rd(DCTL) & DCTL_RUN_STOP) ? 1 : 0, rd(DSTS), DSTS_USBLNKST(rd(DSTS)),
	    (rd(DSTS) & DSTS_DEVCTRLHLT) ? 1 : 0, rd(DEVTEN), rd(GEVNTADRHI), rd(GEVNTADRLO), rd(GEVNTSIZ), rd(GEVNTCOUNT));
}

/* the controller stopped: pull-up off, then its events masked (gadget.c dwc3_gadget_run_stop(, 0), 1733-1800) */
bool
dwc3_stop(void)
{
	wr(DCTL, rd(DCTL) & ~DCTL_RUN_STOP);
	for (int i = 0; i < 100; i++) {
		uint32_t pending = rd(GEVNTCOUNT) & GEVNTCOUNT_MASK;

		if (rd(DSTS) & DSTS_DEVCTRLHLT) {
			break;
		}
		if (pending != 0) {
			wr(GEVNTCOUNT, pending);        /* the controller does not halt with events waiting to be taken */
			dwc3.ev_pos = (dwc3.ev_pos + pending) % EVT_SIZE;
		}
		delay(1000);
	}
	wr(GEVNTSIZ, GEVNTSIZ_INTMASK | rd(GEVNTSIZ));
	return (rd(DSTS) & DSTS_DEVCTRLHLT) != 0;
}

int
dwc3_dma_alloc(void)
{
	const uint32_t size = usb_disk_on() ? DMA_SIZE_DISK : (usb_msc_on() ? DMA_SIZE_MSC : DMA_SIZE);
	vm_offset_t va = 0;

	if (dwc3.glue->dma_pa != 0) {
		/* the glue's own window: no page of the kernel's, so nothing of it is in a cache */
		if (dwc3.glue->dma_size < round_page(size)) {
			return ENOMEM;
		}
		dwc3.dma_pa = dwc3.glue->dma_pa;
	} else if (kmem_alloc_contig(kernel_map, &va, round_page(size), PAGE_MASK, 0, 0,
	    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		return ENOMEM;
	} else {
		/* Any address: the 9810's DWC3 takes 64-bit TRB and event-buffer pointers, and RAM sits above 4 GB
		 * (0x880000000 seen on the S9). */
		FlushPoC_DcacheRegion(va, round_page(size));
		dwc3.dma_pa = kvtophys(va);
	}
	dwc3.dma = (volatile uint8_t *)ml_io_map_unmappable((vm_offset_t)dwc3.dma_pa, round_page(size), VM_WIMG_WCOMB);
	if (dwc3.dma == NULL) {
		return ENOMEM;
	}
	for (uint32_t i = 0; i < size; i += 4) {
		*(volatile uint32_t *)(dwc3.dma + i) = 0;
	}
	return 0;
}

/* step 3: the core reset and set up as a device, the pull-up still off */
int
dwc3_core_init(void)
{
	const struct dwc3_tune *tune = dwc3.glue->tune;
	uint32_t id = rd(GSNPSID), v;
	int us;

	if (!dwc3_is_known(id)) {
		say("usb: 3: GSNPSID %08x is not a DWC3's: stopping\n", id);
		return ENODEV;
	}
	say("usb: 3: device soft reset (DCTL CSFTRST)\n");
	wr(DCTL, DCTL_CSFTRST);
	for (us = 0; us < 500000 && (rd(DCTL) & DCTL_CSFTRST); us += 10) {
		delay(10);
	}
	if (rd(DCTL) & DCTL_CSFTRST) {
		say("usb: 3: the soft reset did not finish in 500 ms (DCTL %08x): the PHY's clock is not there? stopping\n", rd(DCTL));
		return ETIMEDOUT;
	}
	say("usb: 3: reset done in %d us\n", us);

	if (tune->reset_settle_ms != 0) {
		IOSleep(tune->reset_settle_ms);
	}

	/* the 2.0 PHY interface (dwc3_phy_setup, core.c:637-765), device mode, the bus, the reference clock: the glue's say */
	wr(GUSB2PHYCFG, dwc3_tune_gusb2(tune, rd(GUSB2PHYCFG), dwc3.susphy != 0));
	wr(GCTL, dwc3_tune_gctl(tune, rd(GCTL)));
	wr(GSBUSCFG0, dwc3_tune_gsbuscfg0(tune, rd(GSBUSCFG0), id));
	wr(GSBUSCFG1, rd(GSBUSCFG1) | tune->gsbuscfg1_set);
	wr(GUCTL, dwc3_tune_guctl(tune, rd(GUCTL)));
	if (tune->refclk_hz != 0 || tune->sof_30mhz != 0) {
		wr(GFLADJ, dwc3_tune_gfladj(tune, rd(GFLADJ)));
	}

	/* the event buffer (core.c dwc3_event_buffers_setup, 476-495) */
	dwc3.ev_pos = 0;
	wr(GEVNTADRLO, (uint32_t)(dwc3.dma_pa + EVT_OFF));
	wr(GEVNTADRHI, (uint32_t)((dwc3.dma_pa + EVT_OFF) >> 32));
	wr(GEVNTSIZ, EVT_SIZE);
	wr(GEVNTCOUNT, 0);

	/* DCFG: the speed, address 0, no LPM (bcdUSB 2.00) */
	v = rd(DCFG) & ~(DCFG_SPEED_MASK | DCFG_DEVADDR_MASK | DCFG_LPM_CAP);
	wr(DCFG, v | (dwc3.full_speed ? DCFG_FULLSPEED : DCFG_HIGHSPEED));
	wr(DEVTEN, DEVTEN_DISCONNEVTEN | DEVTEN_USBRSTEN | DEVTEN_CONNECTDONEEN | DEVTEN_ULSTCNGEN);

	/* endpoint 0 (gadget.c __dwc3_gadget_ep_enable -> dwc3_gadget_start_config, 533-562) */
	if (dwc3_depcmd(0, CMD_DEPSTARTCFG, 0, 0, 0, NULL) != 0) {
		return EIO;
	}
	for (int p = 0; p < dwc3.npeps; p++) {
		if (dwc3_depcmd(p, CMD_SETTRANSFRESOURCE, DEPXFERCFG_NUM_XFER_RES(1), 0, 0, NULL) != 0) {
			return EIO;
		}
	}
	if (dwc3_ep_config(0, 0, USBACM_EP0_MPS, DEPCFG_ACTION_INIT, 0) != 0 || dwc3_ep_config(1, 0, USBACM_EP0_MPS, DEPCFG_ACTION_INIT, 0) != 0) {
		return EIO;
	}
	wr(DALEPENA, 3);
	usbacm_init(&usb_fn.acm);
	usb_fn.acm.disk = usb_disk_on();
	usb_fn.acm.msc = usb_msc_on();
	dwc3_ep0_start();
	if (dwc3.ep0_state != EP0_SETUP) {
		return EIO;
	}
	dwc3_say("set up");
	return 0;
}

int
dwc3_run(void)
{
	uint32_t v = rd(DCTL) & ~(DCTL_KEEP_CONNECT | DCTL_U1U2_MASK);

	wr(DCTL, v | DCTL_RUN_STOP);
	for (int i = 0; i < 100; i++) {
		if (!(rd(DSTS) & DSTS_DEVCTRLHLT)) {
			return 0;
		}
		delay(1000);
	}
	say("usb: 4: still halted 100 ms after RUN_STOP (DSTS %08x)\n", rd(DSTS));
	return ETIMEDOUT;
}
