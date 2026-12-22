/* SPDX-License-Identifier: MIT-0 */
/*
 * The GIC's device interrupts as a driver gets them, the same on both forks: the iOS 16.5 one's osfmk/arm64/gic_v3_irq.c,
 * which has no header of its own there, and on the Pixel 10 the iOS 27 one's pexpert/arm/gic_v3_spi.c. handler is called
 * for the GIC's INTID (a SPI's number + 32), interrupts off, on the processor that attached it or on the boot processor.
 */
#ifndef HAKIOS_GIC_H
#define HAKIOS_GIC_H

#include <stdbool.h>
#include <stdint.h>
#include <mach/kern_return.h>

kern_return_t gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid), void *context);
/* disabled, and no handler of it running when it returns: not from its handler */
void gic_v3_spi_detach(uint32_t intid);
/* from the handler too: the line held back, and let through again */
void gic_v3_spi_mask(uint32_t intid);
void gic_v3_spi_unmask(uint32_t intid);

#endif
