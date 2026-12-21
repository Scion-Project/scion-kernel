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

/* bus: the stock device tree's number (7: the camera flash and the camera's power chips) */
const char *hakios_lga_i2c_transfer(unsigned bus, uint32_t addr, const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx);

#endif /* _HAKIOS_LGA_I2C_H_ */
