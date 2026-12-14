// SPDX-License-Identifier: MIT-0
/*
 * The pins of an Exynos GPIO bank, changed under the bank's lock: the one way a driver writes a pin-controller register.
 *
 * A bank is four 32-bit registers (CON: a pin's function, 4 bits a pin; DAT: its level, 1 bit; PUD: its pull; DRV: its
 * drive strength), eight pins at most, and it has no set and clear registers: every change of one pin is a read of the
 * whole register, a change of the pin's bits and a write of the whole register. Pins of unrelated drivers share a bank
 * (GPG2 of PERIC0 on the Galaxy S9: the Bluetooth chip's wake, three cameras' resets and the flashlight's enable; GPG0:
 * the sensor hub's standby, the Wi-Fi chip's power, the iris camera's enable), each driver on a thread of its own, so
 * two such changes that overlap lose one of them: a flashlight written dark that is lit again, a sensor put back into
 * reset under its stream. These functions take one spin lock a bank, with interrupts off, around the read and the write
 * (hakios.exynos_gpio.c; the rule itself is hakios.exynos_gpio_rmw.h, which tools/exynos-gpio-test.sh runs with
 * concurrent writers). tools/gpio-write-check.py keeps drivers from writing these registers any other way.
 *
 * A bank is named by its physical address, the block's plus the bank's offset (EXYNOS_GPIO_PERIC0_PA + 0x0C0): the lock
 * is the bank's whatever mapping a driver has of its own. A driver may still read through its own mapping.
 *
 * Context: any, once the bank's page has been used from a thread (the first use maps it; a first use with interrupts
 * off is refused, false). No caller runs at interrupt level today; the lock is taken with interrupts off all the same,
 * so that one may.
 */
#ifndef _HAKIOS_EXYNOS_GPIO_H_
#define _HAKIOS_EXYNOS_GPIO_H_

#include <stdbool.h>
#include <stdint.h>
#include <sys/cdefs.h>

#define EXYNOS_GPIO_CON         0x0     /* 4 bits a pin: 0 input, 1 output, 2.. a function of the SoC's */
#define EXYNOS_GPIO_DAT         0x4     /* 1 bit a pin */
#define EXYNOS_GPIO_PUD         0x8     /* 4 bits a pin: 0 none, 1 down, 3 up */
#define EXYNOS_GPIO_DRV         0xC     /* the drive strength; the field's width is the bank type's */
#define EXYNOS_GPIO_CONPDN      0x10    /* the pins' states while the block is powered down (2 bits a pin): _field() only */
#define EXYNOS_GPIO_PUDPDN      0x14    /* their pulls then: _field() only */
#define EXYNOS_GPIO_PINS        8       /* a bank's pins at most */
#define EXYNOS_GPIO_BANK_SIZE   0x20    /* a bank's registers, and the step from one bank to the next */

__BEGIN_DECLS

/* Each returns false, with nothing written, for a pin over 7, an address that is not a bank's, or a page not mapped. */

/* the pin's level (DAT); its function is left as it is */
bool hakios_exynos_gpio_set(uint64_t bank_pa, unsigned pin, bool high);
/* an output at a level: the level first, then the function (no glitch), both in one hold of the lock */
bool hakios_exynos_gpio_out(uint64_t bank_pa, unsigned pin, bool high);
/* an input (function 0) */
bool hakios_exynos_gpio_in(uint64_t bank_pa, unsigned pin);
/* the pin's function (CON), 0-15 */
bool hakios_exynos_gpio_function(uint64_t bank_pa, unsigned pin, uint32_t function);
/* the pin's pull (PUD), 0-15 */
bool hakios_exynos_gpio_pull(uint64_t bank_pa, unsigned pin, uint32_t pull);
/* the pin's drive strength (DRV), a field of `width` bits (2 or 4, the bank type's) */
bool hakios_exynos_gpio_drive(uint64_t bank_pa, unsigned pin, unsigned width, uint32_t strength);
/* several pins' fields of one register at once: reg is EXYNOS_GPIO_CON, _DAT, _PUD or _DRV; the bits of mask become value's */
bool hakios_exynos_gpio_field(uint64_t bank_pa, uint32_t reg, uint32_t mask, uint32_t value);

/* the pin's level as DAT reads now: 0 or 1; -1 as the others' false */
int hakios_exynos_gpio_get(uint64_t bank_pa, unsigned pin);

__END_DECLS

#endif /* _HAKIOS_EXYNOS_GPIO_H_ */
