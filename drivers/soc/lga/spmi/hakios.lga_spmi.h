/*
 * The Pixel 10's SPMI bus as the kernel's other drivers use it (hakios.lga_spmi.c): bytes read from the registers
 * of one of the power chips on it. NULL with the bytes in buf, else why not, as a sentence for the log. Sleeps; one
 * command at a time. Needs lga_spmi=2 on the command line.
 *
 * One device takes writes, the USB-C port controller, and of those only the ones on its own list
 * (drivers/usb/typec/max77779/hakios.max77779_tcpc_gate.h): lga_spmi=3. There is no way to write to the charger, the
 * gauge or any other device.
 */
#ifndef _HAKIOS_LGA_SPMI_H_
#define _HAKIOS_LGA_SPMI_H_

#include <stddef.h>
#include <stdint.h>

/* the MAX77779's devices on the bus (the stock device tree) */
#define LGA_SPMI_CHARGER        3
#define LGA_SPMI_TYPEC          4               /* the USB-C port controller */
#define LGA_SPMI_GAUGE          6

/* n: 1 to 16, or 1 to 8 above address 0xff */
const char *hakios_lga_spmi_read(uint8_t device, uint16_t addr, uint8_t *buf, size_t n);
/* to the USB-C port controller, if its list has the write */
const char *hakios_lga_spmi_typec_write(uint16_t reg, const uint8_t *bytes, size_t n);

#endif /* _HAKIOS_LGA_SPMI_H_ */
