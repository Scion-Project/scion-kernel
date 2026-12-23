/* SPDX-License-Identifier: MIT-0 */
/*
 * TI's TUSB2E11, the repeater between a SoC's low-voltage USB 2.0 pins (eUSB2) and a connector's D+ and D-: read only,
 * to say whether it is there and lets data through. Plain C: tools/lga-usbc-test.sh. An I2C chip: a register's number
 * written, its byte read. Without its 3.3 V it does not answer at all.
 *
 * Nothing has to be written to it for data: after power it works by itself, and the Pixel 10's own driver sends it
 * nothing either (it only switches its supplies).
 *
 * Sources: the numbers and the meaning of GLOBAL_CONFIG's bit are facts read from Google's GPL-2.0 driver for the chip;
 * none of its code is here. Not read from a chip yet.
 */
#ifndef _HAKIOS_TUSB2E11_H_
#define _HAKIOS_TUSB2E11_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TUSB2E11_ADDR                   0x3eu
#define TUSB2E11_UART_PORT1             0x50    /* the port used as a serial line instead of USB */
#define TUSB2E11_CONFIG_PORT1           0x60
#define TUSB2E11_REV_ID                 0xb0
#define TUSB2E11_GLOBAL_CONFIG          0xb2
#define   TUSB2E11_PORT1_OFF            (1u << 6)

struct tusb2e11_io {
	const char *(*read)(void *ctx, uint8_t reg, uint8_t *v);        /* NULL, or why not */
	void *ctx;
};

struct tusb2e11_state {
	uint8_t revision, global_config, uart_port1, config_port1;
};

static inline const char *
tusb2e11_look(const struct tusb2e11_io *io, struct tusb2e11_state *s)
{
	const char *why;

	if ((why = io->read(io->ctx, TUSB2E11_REV_ID, &s->revision)) != NULL ||
	    (why = io->read(io->ctx, TUSB2E11_GLOBAL_CONFIG, &s->global_config)) != NULL ||
	    (why = io->read(io->ctx, TUSB2E11_UART_PORT1, &s->uart_port1)) != NULL) {
		return why;
	}
	return io->read(io->ctx, TUSB2E11_CONFIG_PORT1, &s->config_port1);
}

static inline bool
tusb2e11_passes(const struct tusb2e11_state *s)
{
	return !(s->global_config & TUSB2E11_PORT1_OFF);
}

#endif /* _HAKIOS_TUSB2E11_H_ */
