/*
 * The arithmetic of the Galaxy S9's half of its Bluetooth (hakios.bcm4361_bt.c): its UART's divisor and one bit of its GPIO
 * expander. Plain C with no kernel headers; tools/bcm_hci_test.c checks it on a computer (tools/bcm-hci-test.sh).
 *
 *   the UART     the divisor of an Exynos UART for a baud rate from its clock: UBRDIV = div / 16 - 1 and UFRACVAL =
 *                div % 16, where div = clock / baud, rounded up when that lands nearer (unless the sixteenths are 15),
 *                as Samsung's serial driver does (drivers/tty/serial/samsung.c:1088-1110 and 1186-1212).
 *
 * The GPL source was read for these facts (numbers, the rounding rule), not copied.
 */
#ifndef _HAKIOS_BCM4361_UART_H_
#define _HAKIOS_BCM4361_UART_H_

#include <stdbool.h>
#include <stdint.h>

/* ---- the UART's divisor --------------------------------------------------------------------------------------- */

struct exynos_uart_div {
	uint32_t ubrdiv;                /* UBRDIV (0x28) */
	uint32_t fracval;               /* UFRACVAL (0x2C): sixteenths */
	uint32_t actual;                /* the baud rate that gives */
};

/* false when the clock is too slow for the rate (fewer than 16 clocks a bit) or a value is 0. */
static inline bool
exynos_uart_divisor(uint32_t clock_hz, uint32_t baud, struct exynos_uart_div *d)
{
	uint32_t div;

	if (clock_hz == 0 || baud == 0 || clock_hz / baud < 16) {
		return false;
	}
	div = clock_hz / baud;
	if ((div & 15) != 15) {
		uint32_t down = clock_hz / div, up = clock_hz / (div + 1);
		uint32_t e_down = baud > down ? baud - down : down - baud;
		uint32_t e_up = baud > up ? baud - up : up - baud;

		if (e_down > e_up) {
			div++;
		}
	}
	d->ubrdiv = div / 16 - 1;
	d->fracval = div & 15;
	d->actual = clock_hz / div;
	return true;
}

/* ---- the GPIO expander (PCAL6524): one bit of a port register --------------------------------------------------- */

static inline uint8_t
pcal_with_bit(uint8_t value, unsigned bit, bool on)
{
	return on ? (uint8_t)(value | (1u << bit)) : (uint8_t)(value & ~(1u << bit));
}

#endif /* _HAKIOS_BCM4361_UART_H_ */
