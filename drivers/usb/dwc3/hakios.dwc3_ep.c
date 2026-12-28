/* SPDX-License-Identifier: MIT-0 */
/*
 * The DWC3's physical endpoints: the endpoint commands (configure, start and end a transfer), one transfer at a time and
 * one TRB each (LST set), each TRB in its own cache line of the memory hakios.dwc3_core.c maps.
 * Facts (no code): gadget.c's dwc3_gadget_set_ep_config (564-646) and dwc3_stop_active_transfer of Samsung's kernel fork
 * for the Galaxy S9 (Scion-Project/android_kernel_samsung_exynos9810, lineage-24.0, e5906667068e), GPL-2.0.
 */
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>

#include "hakios.dwc3_internal.h"

static inline int
trb_slot(int p)
{
	return p >= PEP_NOTIFY ? p - 1 : p;
}

volatile struct dwc3_trb *
dwc3_trb_of(int p)
{
	return (volatile struct dwc3_trb *)(dwc3.dma + TRB_OFF(trb_slot(p)));
}

static inline uint64_t
trb_pa(int p)
{
	return dwc3.dma_pa + TRB_OFF(trb_slot(p));
}

int
dwc3_depcmd(int p, uint32_t cmd, uint32_t p0, uint32_t p1, uint32_t p2, uint32_t *out)
{
	uint32_t base = DEP_BASE((uint32_t)p), v = 0;

	wr(base + DEPCMDPAR2, p2);
	wr(base + DEPCMDPAR1, p1);
	wr(base + DEPCMDPAR0, p0);
	wr(base + DEPCMD, cmd | DEPCMD_CMDACT);
	for (int us = 0; us < 5000; us++) {
		v = rd(base + DEPCMD);
		if (!(v & DEPCMD_CMDACT)) {
			if (out != NULL) {
				*out = v;
			}
			if (DEPCMD_STATUS(v) != 0) {
				say("usb: endpoint %d command %x: status %u\n", p, cmd & 0xf, DEPCMD_STATUS(v));
				return EIO;
			}
			return 0;
		}
		delay(1);
	}
	say("usb: endpoint %d command %x: no answer in 5 ms (DEPCMD %08x)\n", p, cmd & 0xf, v);
	return ETIMEDOUT;
}

int
dwc3_start_xfer(int p, uint64_t buf_pa, uint32_t len, uint32_t trbctl)
{
	volatile struct dwc3_trb *t = dwc3_trb_of(p);
	uint32_t v = 0;
	uint64_t tp = trb_pa(p);

	t->bpl = (uint32_t)buf_pa;
	t->bph = (uint32_t)(buf_pa >> 32);
	t->size = len & TRB_SIZE_MASK;
	t->ctrl = trbctl | TRB_CTRL_LST | TRB_CTRL_IOC | TRB_CTRL_ISP_IMI | TRB_CTRL_HWO;
	__asm__ volatile ("dsb sy" ::: "memory");
	if (dwc3_depcmd(p, CMD_STARTTRANSFER, (uint32_t)(tp >> 32), (uint32_t)tp, 0, &v) != 0) {
		return EIO;
	}
	dwc3.pep[p].active = true;
	dwc3.pep[p].rsc = DEPCMD_RSC_IDX(v);
	dwc3.pep[p].len = len;
	return 0;
}

void
dwc3_end_xfer(int p)
{
	if (!dwc3.pep[p].active) {
		return;
	}
	(void)dwc3_depcmd(p, CMD_ENDTRANSFER | DEPCMD_HIPRI_FORCERM | DEPCMD_PARAM(dwc3.pep[p].rsc), 0, 0, 0, NULL);
	delay(100);             /* as gadget.c's dwc3_stop_active_transfer waits */
	dwc3.pep[p].active = false;
}

uint32_t
dwc3_xfer_done(int p)
{
	uint32_t left = dwc3_trb_of(p)->size & TRB_SIZE_MASK;

	return dwc3.pep[p].len > left ? dwc3.pep[p].len - left : 0;
}

int
dwc3_ep_config(int p, uint32_t type, uint32_t mps, uint32_t action, uint32_t interval_m1)
{
	uint32_t p0 = DEPCFG_EP_TYPE(type) | DEPCFG_MPS(mps) | action;
	uint32_t p1 = DEPCFG_XFER_COMPLETE_EN | DEPCFG_EP_NUMBER((uint32_t)p);

	if (p & 1) {
		p0 |= DEPCFG_FIFO_NUMBER((uint32_t)p >> 1);
	}
	if (type == 0) {
		p1 |= DEPCFG_XFER_NOT_READY_EN;
	} else {
		p1 |= DEPCFG_XFER_IN_PROGRESS_EN;
	}
	if (type == 3) {
		p1 |= DEPCFG_BINTERVAL_M1(interval_m1);
	}
	return dwc3_depcmd(p, CMD_SETEPCONFIG, p0, p1, 0, NULL);
}

void
dwc3_ep_enable(uint32_t physical)
{
	wr(DALEPENA, rd(DALEPENA) | physical);
}

void
dwc3_ep_disable(uint32_t physical)
{
	wr(DALEPENA, rd(DALEPENA) & ~physical);
}

/* msc5: the endpoints' hardware state as log lines, for hakdevd's `log` (recoverable without re-enumeration).
 * msc6: widened -- a timestamp, the counters, the FIFOs' sizes and free space, GETEPSTATE per endpoint, and the
 * event buffer's head and its unread tail: enough to see where a completion went missing. Read-only: nothing here
 * changes what the controller does (the GDBGFIFOSPACE picks only aim its own readout at one queue at a time). */
void
dwc3_dump_eps(const char *why)
{
	say("usb dwc3 dump (%s): t %llu DALEPENA %08x DCFG %08x DSTS %08x DEVTEN %08x GEVNTCOUNT %08x resets %llu events %llu evpos %u\n",
	    why, mach_absolute_time(), rd(DALEPENA), rd(DCFG), rd(DSTS), rd(DEVTEN), rd(GEVNTCOUNT),
	    dwc3.n_resets, dwc3.n_events, dwc3.ev_pos);
	say("usb dwc3 dump: GHWPARAMS3 %08x GHWPARAMS7 %08x (ram1 %u ram2 %u) GDBGEPINFO0 %08x GDBGEPINFO1 %08x\n",
	    rd(GHWPARAMS3), rd(GHWPARAMS7), GHWPARAMS7_RAM1_DEPTH(rd(GHWPARAMS7)), GHWPARAMS7_RAM2_DEPTH(rd(GHWPARAMS7)),
	    rd(GDBGEPINFO0), rd(GDBGEPINFO1));
	say("usb dwc3 dump: GRXFIFOSIZ %08x %08x %08x %08x | GTXFIFOSIZ %08x %08x %08x %08x\n",
	    rd(GRXFIFOSIZ(0)), rd(GRXFIFOSIZ(1)), rd(GRXFIFOSIZ(2)), rd(GRXFIFOSIZ(3)),
	    rd(GTXFIFOSIZ(0)), rd(GTXFIFOSIZ(1)), rd(GTXFIFOSIZ(2)), rd(GTXFIFOSIZ(3)));
	{
		uint32_t tx[8], rx[8];

		for (int i = 0; i < 8; i++) {
			wr(GDBGFIFOSPACE, GDBGFIFOSPACE_NUM((uint32_t)i) | GDBGFIFOSPACE_TYPE_TX);
			tx[i] = GDBGFIFOSPACE_SPACE(rd(GDBGFIFOSPACE));
			wr(GDBGFIFOSPACE, GDBGFIFOSPACE_NUM((uint32_t)i) | GDBGFIFOSPACE_TYPE_RX);
			rx[i] = GDBGFIFOSPACE_SPACE(rd(GDBGFIFOSPACE));
		}
		say("usb dwc3 dump: fifo free TX %u %u %u %u %u %u %u %u | RX %u %u %u %u %u %u %u %u\n",
		    tx[0], tx[1], tx[2], tx[3], tx[4], tx[5], tx[6], tx[7],
		    rx[0], rx[1], rx[2], rx[3], rx[4], rx[5], rx[6], rx[7]);
	}
	/*
	 * msc7: every endpoint's DEPCFG read back straight from its DEPCMDPAR0/PAR1 registers. DEPCMDPAR0 carries EP
	 * type, MPS, FIFO number and the action; DEPCMDPAR1 carries the EP number and the interrupt enables. This is the
	 * only way to learn which RX/TX FIFO queue EP6 (the MSC's bulk out, a dead one) is actually mapped to -- the
	 * free-space readout above names queues, not endpoints, and dwc3_ep_config() writes FIFO_NUMBER only for the odd
	 * (IN) endpoints, leaving every OUT at the reset default of 0.
	 */
	for (int p = 0; p < NPEPS; p++) {
		uint32_t base = DEP_BASE((uint32_t)p);
		uint32_t par0 = rd(base + DEPCMDPAR0);
		uint32_t par1 = rd(base + DEPCMDPAR1);

		say("usb dwc3 dump: ep%d DEPCFG p0 %08x p1 %08x | type %u mps %u fifo %u epnum %u xferdone %u xferprog %u notready %u\n",
		    p, par0, par1,
		    (par0 >> 1) & 3u, (par0 >> 3) & 0x7ffu, (par0 >> 17) & 0x1fu,
		    (par1 >> 25) & 0x1fu,
		    (par1 >> 8) & 1u, (par1 >> 9) & 1u, (par1 >> 10) & 1u);
	}
	say("usb dwc3 dump: evxc %llu %llu %llu %llu %llu %llu %llu %llu evev %llu evlast %08x\n",
	    dwc3.n_evxc[0], dwc3.n_evxc[1], dwc3.n_evxc[2], dwc3.n_evxc[3],
	    dwc3.n_evxc[4], dwc3.n_evxc[5], dwc3.n_evxc[6], dwc3.n_evxc[7],
	    dwc3.n_evev, dwc3.last_ev);
	for (int p = 2; p < NPEPS; p++) {
		uint32_t base = DEP_BASE((uint32_t)p);
		volatile struct dwc3_trb *t = dwc3_trb_of(p);

		say("usb dwc3 dump: ep%d DEPCMD %08x PAR2 %08x PAR1 %08x PAR0 %08x | trb ctrl %08x size %08x | act %u rsc %u len %u\n",
		    p, rd(base + DEPCMD), rd(base + DEPCMDPAR2), rd(base + DEPCMDPAR1), rd(base + DEPCMDPAR0),
		    (unsigned)t->ctrl, (unsigned)t->size, (unsigned)dwc3.pep[p].active,
		    dwc3.pep[p].rsc, dwc3.pep[p].len);
	}
	for (int p = 0; p < NPEPS; p++) {
		uint32_t v = 0;

		(void)dwc3_depcmd(p, CMD_GETEPSTATE, 0, 0, 0, &v);   /* its own say() reports a command that fails */
		say("usb dwc3 dump: ep%d GETEPSTATE %08x\n", p, v);
	}
	for (int i = 0; i < 8; i += 4) {
		volatile const uint32_t *e = (volatile const uint32_t *)(dwc3.dma + EVT_OFF + (size_t)i * 4u);

		say("usb dwc3 dump: ev@%d %08x %08x %08x %08x\n", i, e[0], e[1], e[2], e[3]);
	}
	for (int i = 0; i < 8; i += 4) {
		uint32_t w[4];

		for (int j = 0; j < 4; j++) {
			w[j] = *(volatile uint32_t *)(dwc3.dma + EVT_OFF + ((dwc3.ev_pos + (uint32_t)i + (uint32_t)j * 4u) % EVT_SIZE));
		}
		say("usb dwc3 dump: unread@%u+%d %08x %08x %08x %08x\n", dwc3.ev_pos, i, w[0], w[1], w[2], w[3]);
	}
}
