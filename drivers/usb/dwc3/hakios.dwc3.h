/* SPDX-License-Identifier: MIT-0 */
/*
 * The DWC3 as a USB device, as the function on it (drivers/usb/function) and the poll see it: the link's state, the
 * memory the controller reaches, a transfer on an endpoint. The parts behind it are hakios.dwc3_internal.h's. Only the
 * poll's thread calls these (hakios.dwc3.c, tick()), or the way back to the loader once that is stopped.
 */
#ifndef _HAKIOS_DWC3_H_
#define _HAKIOS_DWC3_H_

#include <stdbool.h>
#include <stdint.h>
#include <mach/mach_types.h>
#include "hakios.dwc3_regs.h"
#include "hakios.usb_glue.h"

/* physical endpoints: 0 ep0 OUT, 1 ep0 IN, 2 EP1 OUT, 3 EP1 IN, 5 EP2 IN; with the disk (usb_disk=1) 6 EP3 OUT, 7 EP3 IN */
#define PEP_OUT                 2
#define PEP_IN                  3
#define PEP_NOTIFY              5
#define PEP_DISK_OUT            6
#define PEP_DISK_IN             7
#define NPEPS                   8
#define NPEPS_PLAIN             6       /* without the disk: the other two are never touched */

/* memory the controller reaches: one 32 KB block, mapped uncached (hakios.dwc3_core.c, dwc3_dma_alloc()) */
#define DMA_SIZE                (32 * 1024)
/* and after it, only with the disk: a question on its way out, and an answer (hakios.usb_disk.c), whole packets of it */
#define DISK_ASK_OFF            (DMA_SIZE + 0x0000u)
#define DISK_ANSWER_OFF         (DMA_SIZE + 0x1000u)
#define DISK_ANSWER_SIZE        (128u * 1024u + 512u)
#define DMA_SIZE_DISK           (DMA_SIZE + 0x1000u + 0x21000u)
/* and after it, only with the storage function (usb_msc=1, never beside the disk): the two wrappers and the data
 * stage's chunk (hakios.usb_msc.c), which moves a read or a write through it piece by piece */
#define MSC_CBW_OFF             (DMA_SIZE + 0x0000u)       /* a whole packet of room: 512 bytes */
#define MSC_CSW_OFF             (DMA_SIZE + 0x0400u)
#define MSC_DATA_OFF            (DMA_SIZE + 0x1000u)
#define MSC_DATA_SIZE           (64u * 1024u)
#define DMA_SIZE_MSC            (DMA_SIZE + 0x1000u + MSC_DATA_SIZE)
#define EVT_OFF                 0x0000u
#define EVT_SIZE                4096u
#define TRB_OFF(slot)           (0x1000u + (slot) * 64u)       /* one TRB per cache line */
#define EP0_OFF                 0x2000u         /* 512 bytes */
#define OUT_OFF                 0x2400u         /* 512 bytes */
#define IN_OFF                  0x4000u
#define IN_CHUNK                16384u

struct dwc3_link {
	const struct hakios_usb_glue *glue;
	uint32_t        glue_flags, steps, full_speed, susphy;
	vm_offset_t     regs;
	int             npeps;                  /* physical endpoints in use: NPEPS_PLAIN, or all */
	volatile uint8_t *dma;
	uint64_t        dma_pa;
	uint32_t        ev_pos;
	bool            connected, high_speed;
	bool            link_stopped;           /* VBUS went: transfers ended, the pull-up off, the PHY down */
	struct { bool active; uint32_t rsc; uint32_t len; } pep[NPEPS];
	int             ep0_state;              /* hakios.dwc3_internal.h */
	uint32_t        resets_no_setup, resets_no_config;
	uint32_t        say_resets, say_setups; /* log lines left; a restart gives some back */
	uint64_t        last_heard;             /* mach_absolute_time of the host's last SOF or reset, or of the last restart */
	uint64_t        last_phy_say;
	uint64_t        n_resets, n_setups, n_stalls, n_events, n_restarts;
	uint64_t        n_evxc[NPEPS];          /* msc5: XFERCOMPLETE events per physical endpoint, counted before any routing */
	uint64_t        n_evev;                 /* msc5: endpoint events that were not a completion: the router let them pass */
	uint32_t        last_ev;                /* msc5: the last raw event word, for whatever the router did not recognise */
	char            state[24];              /* kern.hakios.usb.state */
};
extern struct dwc3_link dwc3;

/* hakios.dwc3_ep.c: one transfer at a time on a physical endpoint; 0 or an errno */
int dwc3_start_xfer(int p, uint64_t buf_pa, uint32_t len, uint32_t trbctl);
void dwc3_end_xfer(int p);
uint32_t dwc3_xfer_done(int p);         /* how many bytes the transfer that has just ended moved */
int dwc3_ep_config(int p, uint32_t type, uint32_t mps, uint32_t action, uint32_t interval_m1);
void dwc3_ep_enable(uint32_t physical); /* a bit per physical endpoint */
void dwc3_ep_disable(uint32_t physical);
void dwc3_dump_eps(const char *why);     /* msc5: the endpoints' hardware state as log lines; hakdevd's `log` recovers them */

/* hakios.dwc3.c: the controller's events looked at now, by a thread that waits for one; false: somebody else has it, or there is no link */
bool dwc3_poll_now(void);

/* hakios.dwc3.c: the ACM's events and pump now, for the KDP debugger's thread while it owns the machine (#11); false: busy could not be taken */
bool dwc3_acm_poll_now(void);

/* hakios.dwc3_link.c */
void dwc3_set_state(const char *s);
void dwc3_link_say(int (*out)(const char *, ...), const char *when);
/* the host has configured the link: the checks for a stuck one start over */
void dwc3_link_configured(void);
/* asked on the console, done by the poll: a restart; the pull-up off for ms; the check for a stuck link on or off */
void dwc3_link_ask_restart(void);
void dwc3_link_ask_drop(uint32_t ms);
void dwc3_link_check(bool on);

/* for the rest of the kernel: VBUS as the port driver reads it; has a computer configured the link; the way back to the loader */
void hakios_usb_gadget_vbus(bool present);
bool hakios_usb_gadget_host(void);
void hakios_usb_gadget_quiesce(void);

#endif /* _HAKIOS_DWC3_H_ */
