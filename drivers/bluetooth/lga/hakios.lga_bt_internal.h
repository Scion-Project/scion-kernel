/* SPDX-License-Identifier: MIT-0 */
/*
 * What the three files of the Pixel 10's Bluetooth share: hakios.lga_bt.c (its steps), hakios.lga_bt_hw.c (the serial port and
 * the chip's power) and hakios.lga_bt_phone.c (what the phone has: the patch and the address).
 */
#ifndef _HAKIOS_LGA_BT_INTERNAL_H_
#define _HAKIOS_LGA_BT_INTERNAL_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.bcm_link.h"

/* ---- hakios.lga_bt_hw.c. false: said why ---- */
#define LGA_BT_FIRST_BAUD       115200u         /* the chip's after its reset; without flow control */

void lga_bt_look(void);                         /* the subsystem's state and the chip's two lines, read */
bool lga_bt_port_on(void);                      /* the port's subsystem, clocks and reset; its set made a UART; the block found */
bool lga_bt_port_loop(void);                    /* at LGA_BT_FIRST_BAUD, through its own loop */
void lga_bt_port_off(void);                     /* its two clocks stopped */
bool lga_bt_chip_on(void);                      /* the four pads the port's, then the chip's power */
void lga_bt_chip_off(const char *why);          /* and the pads as they were found */
bool lga_bt_clear_to_send(void);
extern const struct bcm_link_ops lga_bt_link_ops;

/* ---- hakios.lga_bt_phone.c ---- */
bool lga_bt_read_address(void);                 /* the phone has one: said, but not which */
bool lga_bt_address(uint8_t want[6], const char **from);
const uint8_t *lga_bt_patch(char *name, size_t cap, uint64_t *size);

#endif /* _HAKIOS_LGA_BT_INTERNAL_H_ */
