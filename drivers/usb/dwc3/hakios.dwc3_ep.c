/* SPDX-License-Identifier: MIT-0 */
/*
 * The DWC3's physical endpoints: the endpoint commands (configure, start and end a transfer), one transfer at a time and
 * one TRB each (LST set), each TRB in its own cache line of the memory hakios.dwc3_core.c maps.
 * Facts (no code): gadget.c's dwc3_gadget_set_ep_config (564-646) and dwc3_stop_active_transfer of Samsung's kernel fork
 * for the Galaxy S9 (Scion-Project/android_kernel_samsung_exynos9810, lineage-24.0, e5906667068e), GPL-2.0.
 */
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
