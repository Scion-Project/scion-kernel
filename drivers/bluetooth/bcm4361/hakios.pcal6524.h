/*
 * hakios.pcal6524.h: the Galaxy S9's port expander (PCAL6524 on USI10_I2C), for the drivers whose pin is on it. The Bluetooth driver
 * has its bus (hakios.bcm4361_bt.c).
 */
#ifndef _HAKIOS_PCAL6524_H_
#define _HAKIOS_PCAL6524_H_

#include <stdbool.h>

/* A pin of port 0 made an output at a level; not BT_EN's (bit 7). False: the expander does not answer or is held in reset. */
bool hakios_pcal6524_p0(unsigned bit, bool high);

#endif
