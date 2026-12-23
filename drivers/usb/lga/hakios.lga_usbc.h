/* SPDX-License-Identifier: MIT-0 */
/*
 * What the Pixel 10's USB link (hakios.lga_usb.c) asks of its USB-C driver (hakios.lga_usbc.c), as its glue's two hooks
 * (hakios.usb_glue.h). Both return at once.
 */
#ifndef _HAKIOS_LGA_USBC_H_
#define _HAKIOS_LGA_USBC_H_

/* the console's "usb": the port's state in the log */
void hakios_lga_usbc_console(const char *arg);
/* a cable is in and no computer talks: the way of the data looked at, and the switch closed if the step allows it */
void hakios_lga_usbc_no_host(void);

#endif /* _HAKIOS_LGA_USBC_H_ */
