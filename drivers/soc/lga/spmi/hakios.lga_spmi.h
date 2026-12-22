/*
 * The Pixel 10's SPMI bus as the kernel's other drivers use it (hakios.lga_spmi.c): bytes read from the registers
 * of one of the power chips on it. NULL with the bytes in buf, else why not, as a sentence for the log. Sleeps; one
 * read at a time. Needs lga_spmi=2 on the command line. There is no write, here or underneath.
 */
#ifndef _HAKIOS_LGA_SPMI_H_
#define _HAKIOS_LGA_SPMI_H_

#include <stddef.h>
#include <stdint.h>

/* the MAX77779's devices on the bus (the stock device tree) */
#define LGA_SPMI_CHARGER        3
#define LGA_SPMI_GAUGE          6

/* n: 1 to 16, or 1 to 8 above address 0xff */
const char *hakios_lga_spmi_read(uint8_t device, uint16_t addr, uint8_t *buf, size_t n);

#endif /* _HAKIOS_LGA_SPMI_H_ */
