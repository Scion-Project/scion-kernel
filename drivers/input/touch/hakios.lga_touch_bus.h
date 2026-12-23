/* SPDX-License-Identifier: MIT-0 */
/*
 * Who drives the Pixel 10's touch screen's bus, settled with the always-on core (hakios.lga_touch_bus.c). For the touch
 * driver's one thread. The functions that return a string return NULL when it is done, else why not, as a sentence for the
 * log.
 */
#ifndef _HAKIOS_LGA_TOUCH_BUS_H_
#define _HAKIOS_LGA_TOUCH_BUS_H_

#include <stdbool.h>

/* once, before the others. Not NULL: the always-on core is not started by this kernel, and there is nobody to ask */
const char *hakios_lga_touch_bus_open(void);

/* true once after the always-on core (re)started or said so: the bus is to be asked for again. Costs next to nothing */
bool hakios_lga_touch_bus_unsettled(void);

/* asks for the bus and waits for the answer, 1.5 s at most. NULL: it is the main CPU's */
const char *hakios_lga_touch_bus_ask(void);

#endif /* _HAKIOS_LGA_TOUCH_BUS_H_ */
