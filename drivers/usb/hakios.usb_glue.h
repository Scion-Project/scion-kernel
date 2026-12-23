/* SPDX-License-Identifier: MIT-0 */
/*
 * What the USB gadget driver (drivers/usb/dwc3, device-neutral: a DesignWare DWC3 in device mode, with the CDC-ACM
 * function of drivers/usb/function) needs from the SoC it runs on: where the controller is, how its clocks, power and PHY
 * are brought up, and the settings a SoC has a say in. One of these per SoC: the Exynos 9810's is in drivers/usb/exynos,
 * the Tensor G5's in drivers/usb/lga.
 */
#ifndef _HAKIOS_USB_GLUE_H_
#define _HAKIOS_USB_GLUE_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.dwc3_tune.h"

#define USB_GLUE_CLK    0x1u    /* usb_gadget_clk=1: open the controller's clocks where the boot left them shut */
#define USB_GLUE_LDO    0x2u    /* usb_gadget_ldo=1: the PHY's supplies into Android's USB mode */

typedef int (*usb_glue_say_t)(const char *format, ...);

struct hakios_usb_glue {
	const char      *name;
	uint64_t        dwc3_pa;        /* the DWC3's registers (its global ones at +0xc100) */
	uint32_t        dwc3_size;
	uint32_t        start_ms;       /* how long after the start of the drivers step 1 is taken; 0: at once */
	const struct dwc3_tune *tune;   /* step 3's settings */
	/* the memory the controller is given, when it cannot be given any page of the kernel's; 0: any page */
	uint64_t        dma_pa;
	uint32_t        dma_size;
	/* the console's verbs for the Galaxy S9's camera, sound, sensors and restart are this SoC's */
	bool            s9_console;
	/* step 1: read what the boot left and say it; true when the DWC3's registers can be read without a bus hang */
	bool            (*look)(usb_glue_say_t say, uint32_t flags);
	/* step 2, first, NULL when look() already said all there is: what it takes to read the DWC3's registers (a
	 * controller found running is stopped before phy_on()); 0 or an errno */
	int             (*power_on)(usb_glue_say_t say, uint32_t flags);
	/* step 2: power, clocks, the PHY up in device mode (high speed; the SuperSpeed lanes held idle); 0 or an errno.
	 * Called again at every restart of the link */
	int             (*phy_on)(usb_glue_say_t say, uint32_t flags);
	/* a line of the PHY's state (the D+/D- line state, VBUS as the link sees it), for the log while enumerating */
	void            (*phy_state)(char *out, unsigned size);
	/* the way back to the loader: the PHY into reset and isolated again (the link already stopped). Must not sleep: the
	 * other processors are stopped */
	void            (*phy_off)(void);
	/* the phone's USB-C switch, NULL when this kernel drives none: a line of the console for it ("" its state); and a cable
	 * is in and no host talks, so that the switch is closed again if it can be */
	void            (*cable_console)(const char *arg);
	void            (*cable_close)(void);
};

/* the link started on this glue, steps 1 to `steps` (hakios.dwc3.c); one glue a kernel: a second is refused, and said */
void hakios_usb_gadget_start(const struct hakios_usb_glue *glue, uint32_t steps, uint32_t flags);

/* drivers/usb/exynos/hakios.exynos_usb.c; NULL from hakios.stubs.c when that driver is left out */
const struct hakios_usb_glue *hakios_usb_glue_exynos9810(void);

/* the Galaxy S9's USB-C switch (hakios.max77705.c, or the stub), which its glue hands on */
void hakios_max77705_usb_console(const char *arg);
void hakios_max77705_usb_close(void);

#endif /* _HAKIOS_USB_GLUE_H_ */
