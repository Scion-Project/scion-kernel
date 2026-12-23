/*
 * The Pixel 10's SPI buses as the kernel's other drivers use them (hakios.lga_spi.c): one message to one device on a
 * bus. NULL when every byte went out and came in, else why not, as a sentence for the log. Sleeps; one message at a
 * time over all buses. Needs lga_spi=3 on the command line.
 */
#ifndef _HAKIOS_LGA_SPI_H_
#define _HAKIOS_LGA_SPI_H_

#include "hakios.dw_ssi.h"

/* A bus that is not started with the others (18, 20) is started by the driver of the devices on it, before the first message. */
const char *hakios_lga_spi_open(unsigned bus);

/* An open bus's pads put on SPI again, after another side of the phone had them and has given them back (20: the touch screen's). */
const char *hakios_lga_spi_pads_back(unsigned bus);

/* bus: the stock device tree's number (15: the modem's boot bus). tx or rx may be NULL (hakios.dw_ssi.h). */
const char *hakios_lga_spi_transfer(unsigned bus, const struct dw_ssi_mode *mode, const uint8_t *tx, uint8_t *rx, size_t n);
/* the same to the device on another of the bus's selects (18: 0 the left amplifier, 1 the right one) */
const char *hakios_lga_spi_transfer_to(unsigned bus, unsigned select, const struct dw_ssi_mode *mode, const uint8_t *tx,
    uint8_t *rx, size_t n);

#endif /* _HAKIOS_LGA_SPI_H_ */
