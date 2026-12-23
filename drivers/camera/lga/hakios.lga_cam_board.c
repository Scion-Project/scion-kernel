/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's hardware under its cameras' power sequence (hakios.lga_cam_seq.h, hakios.lga_cam_rails.h): each step as a
 * pad, a message on an I2C bus or a request to the power-management processor. The policy is hakios.lga_camera.c's.
 *
 * What the stock tree sets besides and this does not: the drive strength and the pull of the clock and reset pads (they
 * stay as the boot loader left them). The tree also says "output-enable" for a clock's pad, and here the pad is let go
 * before the clock block has it, as for every function pad of this kernel; whether the block then drives it by itself is not
 * known. Either would show as four sensors that do not answer although their supplies are good. And the frame-sync pads (LSIO_S 25 to 28), which only matter when two sensors run together.
 *
 * Sources: the phone's stock device tree, Google's factory image CP3A.261005.005 (the pads, the buses); that a sensor clock's pad has
 * it on its first function, a fact read from Google's GPL-2.0 pin table for the SoC. Not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.xnu.h>
#include "hakios.cpm_msg.h"
#include "hakios.lga_cam_board.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.lga_i2c.h"

#define MCLK_FUNCTION           1
#define BUSY_WAIT_US            1000            /* longer than this, and the wait sleeps */

static void
wait_us(void *ctx __unused, uint32_t us)
{
	if (us < BUSY_WAIT_US) {
		delay((int)us);
	} else {
		delay_for_interval(us, NSEC_PER_USEC);
	}
}

static const char *
slg_rd(void *ctx __unused, uint16_t reg, uint8_t *value)
{
	const uint8_t tx[2] = { (uint8_t)(reg >> 8), (uint8_t)reg };
	return hakios_lga_i2c_transfer(LGA_CAM_POWER_BUS, SLG_ADDR, tx, sizeof(tx), value, 1);
}

static const char *
slg_wr(void *ctx __unused, uint16_t reg, uint8_t value)
{
	const uint8_t tx[3] = { (uint8_t)(reg >> 8), (uint8_t)reg, value };
	return hakios_lga_i2c_transfer(LGA_CAM_POWER_BUS, SLG_ADDR, tx, sizeof(tx), NULL, 0);
}

static const char *
converter_rd(void *ctx __unused, uint8_t reg, uint8_t *value)
{
	return hakios_lga_i2c_transfer(LGA_CAM_POWER_BUS, RT6160_ADDR, &reg, 1, value, 1);
}

static const char *
converter_wr(void *ctx __unused, uint8_t reg, uint8_t value)
{
	const uint8_t tx[2] = { reg, value };
	return hakios_lga_i2c_transfer(LGA_CAM_POWER_BUS, RT6160_ADDR, tx, sizeof(tx), NULL, 0);
}

static const char *
pmic_pad(void *ctx __unused, uint16_t pad, bool high)
{
	return hakios_lga_cpm_cam_pad(pad, high);
}

static const char *
io_supply(void *ctx __unused, bool on)
{
	return hakios_lga_cpm_cam_io(on);
}

/* a pad of the SoC as a plain output at that level */
static const char *
pad_out(enum lga_gpio_bank bank, uint32_t pad, bool high)
{
	struct lga_pad_state is;
	const char *why = hakios_lga_gpio_read(bank, pad, &is);
	if (why == NULL && is.driven && lga_pad_function_of(is.function) != LGA_PAD_PLAIN) {
		why = hakios_lga_gpio_release(bank, pad);       /* as something before this kernel left it */
	}
	if (why == NULL) {
		why = hakios_lga_gpio_function(bank, pad, LGA_PAD_PLAIN);
	}
	return why != NULL ? why : hakios_lga_gpio_drive(bank, pad, high);
}

static const char *
reset(void *ctx __unused, const struct lga_cam_part *part, bool on)
{
	return pad_out(part->reset_lsioe ? LGA_GPIO_LSIOE : LGA_GPIO_LSIOS, part->reset_pad, on);
}

static const char *
sensor_clock(void *ctx __unused, const struct lga_cam_part *part, bool on)
{
	const char *why, *stopped;
	if (on) {
		why = hakios_lga_cpm_cam_mclk(part->mclk, true);
		if (why == NULL) {
			why = hakios_lga_gpio_release(LGA_GPIO_LSIOS, part->mclk_pad);
		}
		return why != NULL ? why : hakios_lga_gpio_function(LGA_GPIO_LSIOS, part->mclk_pad, MCLK_FUNCTION);
	}
	why = pad_out(LGA_GPIO_LSIOS, part->mclk_pad, false);
	stopped = hakios_lga_cpm_cam_mclk(part->mclk, false);
	return why != NULL ? why : stopped;
}

static const char *
lens_reset(void *ctx __unused, bool on)
{
	return pad_out(LGA_GPIO_LSIOS, LGA_CAM_LENS_RESET_PAD, on);
}

static const char *
link_front(void *ctx __unused, bool on)
{
	return pad_out(LGA_GPIO_LSIOS, LGA_CAM_LINK_PAD, on);
}

static const char *
message(void *ctx __unused, uint8_t bus, uint8_t addr, const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx)
{
	return hakios_lga_i2c_transfer(bus, addr, tx, ntx, rx, nrx);
}

static struct lga_cam_power power = {
	.pmic_pad = pmic_pad, .io = io_supply, .wait_us = wait_us,
	.slg = { slg_rd, slg_wr, NULL }, .converter = { converter_rd, converter_wr, NULL },
};

static struct lga_cam_board board = {
	.reset = reset, .clock = sensor_clock, .lens_reset = lens_reset, .link_front = link_front, .message = message,
	.power = &power,
};

struct lga_cam_board *
hakios_lga_cam_board(void)
{
	return &board;
}

const char *
hakios_lga_cam_board_rest(void)
{
	static const struct { uint8_t subsystem, group; } serial[] = { { CPM_SS_LSIO_E, CPM_PD_LSIO_E }, { CPM_SS_LSIO_S, CPM_PD_LSIO_S } };
	const char *why = NULL;
	for (unsigned i = 0; why == NULL && i < sizeof(serial) / sizeof(serial[0]); i++) {
		why = hakios_lga_cpm_power_set(serial[i].subsystem, true);
		if (why == NULL) {
			why = hakios_lga_cpm_domain(serial[i].group, CPM_PD_LSIO_CLI, true);
		}
	}
	for (unsigned cam = 0; why == NULL && cam < LGA_CAMS; cam++) {
		why = reset(NULL, lga_cam_part(cam), false);
		if (why == NULL) {
			why = pad_out(LGA_GPIO_LSIOS, lga_cam_part(cam)->mclk_pad, false);
		}
	}
	if (why == NULL) {
		why = lens_reset(NULL, false);
	}
	return why != NULL ? why : link_front(NULL, false);
}
