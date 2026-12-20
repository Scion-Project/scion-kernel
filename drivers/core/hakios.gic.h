/* SPDX-License-Identifier: MIT-0 */
/*
 * The GIC's device interrupts as the iOS 16.5 fork gives them to a driver (osfmk/arm64/gic_v3_irq.c, which has no header of
 * its own there): handler is called for the GIC's INTID (a SPI's number + 32) on the processor that attached it.
 */
#ifndef HAKIOS_GIC_H
#define HAKIOS_GIC_H

#include <stdbool.h>
#include <stdint.h>
#include <mach/kern_return.h>

kern_return_t gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid), void *context);

#endif
