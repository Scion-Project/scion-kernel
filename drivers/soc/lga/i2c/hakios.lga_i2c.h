/*
 * The Pixel 10's I2C buses as the kernel's other drivers use them (hakios.lga_i2c.c): one message to one device on
 * a bus, bytes written and then bytes read (hakios.dw_i2c.h). NULL when the device took and gave every byte, else
 * why not, as a sentence for the log. Sleeps; one message at a time over all buses. Needs lga_i2c=3 on the command
 * line.
 */
#ifndef _HAKIOS_LGA_I2C_H_
#define _HAKIOS_LGA_I2C_H_

#include <stddef.h>
#include <stdint.h>

/* bus: the stock device tree's number (7: the camera flash and the camera's power chips; 10: the vibration motor's driver;
 * 1, 3, 8, 13: the main, telephoto, front and ultra-wide cameras) */
const char *hakios_lga_i2c_transfer(unsigned bus, uint32_t addr, const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx);
/* NULL when messages can be sent on the bus, else why not; nothing is sent. Waits for a start that is under way */
const char *hakios_lga_i2c_ready(unsigned bus);
/*
 * One of the cameras' buses started, or started again: once the supply behind its pull-ups is on, each time it was off.
 * NULL when it can be used. The other buses start by themselves
 */
const char *hakios_lga_i2c_start(unsigned bus);

#endif /* _HAKIOS_LGA_I2C_H_ */
