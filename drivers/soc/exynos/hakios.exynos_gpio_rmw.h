// SPDX-License-Identifier: MIT-0
/*
 * The rule of hakios.exynos_gpio.c in plain C, so that it runs on the build machine too (tools/exynos_gpio_test.c):
 * every change of an Exynos GPIO bank's register is a read, a change of some bits and a write, all inside one hold of
 * the bank's lock, and a register that already holds the value is not written.
 *
 * The file that includes this one says what a bank is and how it is locked, read and written:
 *   EXYNOS_GPIO_BANK                    the type of a bank (a pointer to it is passed around)
 *   EXYNOS_GPIO_LOCK(bank)              take the bank's lock; nothing else changes the bank's registers until
 *   EXYNOS_GPIO_UNLOCK(bank)            ... it is given back
 *   EXYNOS_GPIO_RD(bank, reg)           the register at offset reg (0x0, 0x4, 0x8, 0xC) of the bank, 32 bits
 *   EXYNOS_GPIO_WR(bank, reg, value)    write it
 */
#ifndef _HAKIOS_EXYNOS_GPIO_RMW_H_
#define _HAKIOS_EXYNOS_GPIO_RMW_H_

#include <stdbool.h>
#include <stdint.h>

#define EXYNOS_GPIO_RMW_CON     0x0u
#define EXYNOS_GPIO_RMW_DAT     0x4u
#define EXYNOS_GPIO_RMW_PUD     0x8u
#define EXYNOS_GPIO_RMW_DRV     0xCu
#define EXYNOS_GPIO_RMW_CONPDN  0x10u           /* the bank's two power-down registers: _field() only */
#define EXYNOS_GPIO_RMW_PUDPDN  0x14u
#define EXYNOS_GPIO_RMW_PINS    8u

/* what a caller may ask for at all */
static inline bool
exynos_gpio_rmw_pin_ok(unsigned pin)
{
	return pin < EXYNOS_GPIO_RMW_PINS;
}

static inline bool
exynos_gpio_rmw_reg_ok(uint32_t reg)
{
	return reg == EXYNOS_GPIO_RMW_CON || reg == EXYNOS_GPIO_RMW_DAT || reg == EXYNOS_GPIO_RMW_PUD ||
	       reg == EXYNOS_GPIO_RMW_DRV || reg == EXYNOS_GPIO_RMW_CONPDN || reg == EXYNOS_GPIO_RMW_PUDPDN;
}

/* a drive-strength field: `width` bits a pin, the eight of them inside the register */
static inline bool
exynos_gpio_rmw_drive_ok(unsigned pin, unsigned width)
{
	return exynos_gpio_rmw_pin_ok(pin) && (width == 2 || width == 4);
}

/* the lock held: the bits of mask become value's; written only if that changes the register */
static inline void
exynos_gpio_rmw_change(EXYNOS_GPIO_BANK *bank, uint32_t reg, uint32_t mask, uint32_t value)
{
	uint32_t old = EXYNOS_GPIO_RD(bank, reg), want = (old & ~mask) | (value & mask);

	if (want != old) {
		EXYNOS_GPIO_WR(bank, reg, want);
	}
}

/* one register's field */
static inline void
exynos_gpio_rmw_field(EXYNOS_GPIO_BANK *bank, uint32_t reg, uint32_t mask, uint32_t value)
{
	EXYNOS_GPIO_LOCK(bank);
	exynos_gpio_rmw_change(bank, reg, mask, value);
	EXYNOS_GPIO_UNLOCK(bank);
}

/* a pin's level */
static inline void
exynos_gpio_rmw_set(EXYNOS_GPIO_BANK *bank, unsigned pin, bool high)
{
	exynos_gpio_rmw_field(bank, EXYNOS_GPIO_RMW_DAT, 1u << pin, high ? 1u << pin : 0);
}

/* a pin an output at a level: the level, then the function, in one hold of the lock */
static inline void
exynos_gpio_rmw_out(EXYNOS_GPIO_BANK *bank, unsigned pin, bool high)
{
	EXYNOS_GPIO_LOCK(bank);
	exynos_gpio_rmw_change(bank, EXYNOS_GPIO_RMW_DAT, 1u << pin, high ? 1u << pin : 0);
	exynos_gpio_rmw_change(bank, EXYNOS_GPIO_RMW_CON, 0xfu << (4 * pin), 1u << (4 * pin));
	EXYNOS_GPIO_UNLOCK(bank);
}

/* a pin's function (0: an input) */
static inline void
exynos_gpio_rmw_function(EXYNOS_GPIO_BANK *bank, unsigned pin, uint32_t function)
{
	exynos_gpio_rmw_field(bank, EXYNOS_GPIO_RMW_CON, 0xfu << (4 * pin), (function & 0xfu) << (4 * pin));
}

/* a pin's pull */
static inline void
exynos_gpio_rmw_pull(EXYNOS_GPIO_BANK *bank, unsigned pin, uint32_t pull)
{
	exynos_gpio_rmw_field(bank, EXYNOS_GPIO_RMW_PUD, 0xfu << (4 * pin), (pull & 0xfu) << (4 * pin));
}

/* a pin's drive strength, a field of `width` bits */
static inline void
exynos_gpio_rmw_drive(EXYNOS_GPIO_BANK *bank, unsigned pin, unsigned width, uint32_t strength)
{
	uint32_t field = (1u << width) - 1;

	exynos_gpio_rmw_field(bank, EXYNOS_GPIO_RMW_DRV, field << (width * pin), (strength & field) << (width * pin));
}

/* a pin's level as DAT reads (no lock: one read) */
static inline int
exynos_gpio_rmw_get(EXYNOS_GPIO_BANK *bank, unsigned pin)
{
	return (int)((EXYNOS_GPIO_RD(bank, EXYNOS_GPIO_RMW_DAT) >> pin) & 1u);
}

#endif /* _HAKIOS_EXYNOS_GPIO_RMW_H_ */
