/*
 * The Tensor G5's pads as the kernel's other drivers reach them (hakios.lga_gpio.c). Each returns NULL when done,
 * else why not, as a sentence for the log. A pin controller's registers are only there while its subsystem has
 * power: the caller sees to that first (hakios.lga_cpm.h). Driving a pad or changing its function needs lga_gpio=2 on the command line.
 */
#ifndef _HAKIOS_LGA_GPIO_H_
#define _HAKIOS_LGA_GPIO_H_

#include "hakios.lga_pad.h"

const char *hakios_lga_gpio_read(enum lga_gpio_bank bank, uint32_t pad, struct lga_pad_state *state);
const char *hakios_lga_gpio_drive(enum lga_gpio_bank bank, uint32_t pad, bool high);
/* no longer driven from here: the pull has the pad again */
const char *hakios_lga_gpio_release(enum lga_gpio_bank bank, uint32_t pad);
/*
 * A wire of a bus this kernel drives by itself, one level at a time (hakios.soft_i2c.h): driven low, or let go for the pull
 * to bring up. Not said in the log, unlike the first hakios_lga_gpio_drive(): it is called for every bit
 */
const char *hakios_lga_gpio_open_drain(enum lga_gpio_bank bank, uint32_t pad, bool high);
/* the pad's own pull (hakios.lga_pad.h's LGA_PAD_PULL_*, or what a read said it was) */
const char *hakios_lga_gpio_pull(enum lga_gpio_bank bank, uint32_t pad, uint8_t pull);
/* the pad on its n-th function (hakios.lga_pad.h; LGA_PAD_PLAIN makes it a plain pad). Not while it is driven from here */
const char *hakios_lga_gpio_function(enum lga_gpio_bank bank, uint32_t pad, uint32_t function);
/* a pad lets its level in, for the block that has it or for a read (its input enable: the same bit on every controller here) */
const char *hakios_lga_gpio_input(enum lga_gpio_bank bank, uint32_t pad);
/* a plain pad's interrupt, up while the pad is low: on; what was caught cleared, once its chip is served (not from the
 * interrupt's handler: it takes a lock); off. Which GIC line it is, is the caller's to know (the device tree's
 * irq-pad-mapping) */
const char *hakios_lga_gpio_low_irq(enum lga_gpio_bank bank, uint32_t pad);
const char *hakios_lga_gpio_irq_done(enum lga_gpio_bank bank, uint32_t pad);
const char *hakios_lga_gpio_no_irq(enum lga_gpio_bank bank, uint32_t pad);

#endif /* _HAKIOS_LGA_GPIO_H_ */
