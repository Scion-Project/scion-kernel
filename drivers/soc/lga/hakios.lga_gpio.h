/*
 * The Tensor G5's pads as the kernel's other drivers reach them (hakios.lga_gpio.c). Each returns NULL when done,
 * else why not, as a sentence for the log. A pin controller's registers are only there while its subsystem has
 * power: the caller sees to that first (hakios.lga_cpm.h). Driving a pad needs lga_gpio=2 on the command line.
 */
#ifndef _HAKIOS_LGA_GPIO_H_
#define _HAKIOS_LGA_GPIO_H_

#include "hakios.lga_pad.h"

const char *hakios_lga_gpio_read(enum lga_gpio_bank bank, uint32_t pad, struct lga_pad_state *state);
const char *hakios_lga_gpio_drive(enum lga_gpio_bank bank, uint32_t pad, bool high);

#endif /* _HAKIOS_LGA_GPIO_H_ */
