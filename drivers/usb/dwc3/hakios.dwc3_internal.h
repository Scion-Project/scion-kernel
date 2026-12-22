/* SPDX-License-Identifier: MIT-0 */
/*
 * What the parts of the DWC3 driver share and nobody else includes: the registers' access, a TRB, endpoint 0's state,
 * and what each part does for the others.
 */
#ifndef _HAKIOS_DWC3_INTERNAL_H_
#define _HAKIOS_DWC3_INTERNAL_H_

#include "hakios.dwc3.h"

struct dwc3_trb {
	uint32_t bpl, bph, size, ctrl;
};

enum { EP0_IDLE, EP0_SETUP, EP0_DATA, EP0_STATUS_WAIT, EP0_STATUS };

static inline uint32_t
rd(uint32_t off)
{
	return *(volatile uint32_t *)(dwc3.regs + off);
}

static inline void
wr(uint32_t off, uint32_t value)
{
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(dwc3.regs + off) = value;
	__asm__ volatile ("dsb sy" ::: "memory");
}

/* hakios.dwc3_ep.c */
volatile struct dwc3_trb *dwc3_trb_of(int p);
int dwc3_depcmd(int p, uint32_t cmd, uint32_t p0, uint32_t p1, uint32_t p2, uint32_t *out);

/* hakios.dwc3_ep0.c */
void dwc3_ep0_start(void);                              /* the next SETUP waited for */
void dwc3_ep0_complete(int p);
void dwc3_ep0_notready(int p, uint32_t status);

/* hakios.dwc3_event.c */
void dwc3_events(void);

/* hakios.dwc3_core.c */
void dwc3_say(const char *when);
bool dwc3_stop(void);
int dwc3_dma_alloc(void);
int dwc3_core_init(void);
int dwc3_run(void);

/* hakios.dwc3_link.c */
void dwc3_link_watch(void);

#endif /* _HAKIOS_DWC3_INTERNAL_H_ */
