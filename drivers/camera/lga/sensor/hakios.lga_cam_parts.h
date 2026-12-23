/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's four cameras as data: where each sensor's registers are, how it says who it is, and the steps that
 * power it up and down. hakios.lga_cam_seq.h runs the steps; nothing here does anything.
 *
 *   main         Samsung GN8       I2C bus 1, 0x10     16-bit registers    0x08e8 at 0x0000
 *   ultra-wide   Sony IMX712       I2C bus 13, 0x1a    8-bit registers     0x07, 0x12 at 0x0016
 *   telephoto    Samsung 3J1       I2C bus 3, 0x10     16-bit registers    0x30a1 at 0x0000
 *   front        Samsung 3J1       I2C bus 8, 0x10     16-bit registers    0x30a1 at 0x0000
 *
 * The telephoto and the front camera are the same sensor and give the same number: only the bus tells them apart, which
 * is why the bus is chosen here and never found by asking.
 *
 * The delays are the stock tree's, in microseconds, each after its step; one after a supply that was already on for
 * another camera, or stays on for one, is skipped. The main sensor's bus can also be I3C, which is how the stock phone
 * runs it; its device tree keeps the settings for I2C, and those are the ones here. The first words to a Samsung sensor
 * select its public register page (0xfcfc) and start its firmware (0x6010), and then it needs its time.
 *
 * Sources: the phone's stock device tree, Google's factory image CP3A.261005.005 (the lwis sensor nodes: buses, addresses, reset
 * pads, clocks, supplies, the order and delays, the two first words of the front and the main sensor; the telephoto's
 * node has none, and gets the front's here because it is the same sensor). The sensors' names, their numbers and where
 * they are read: read from the phone's own camera library by a separate reader, who wrote the facts down; nobody who
 * wrote this file has opened it. Not yet run on a phone.
 */
#ifndef _HAKIOS_LGA_CAM_PARTS_H_
#define _HAKIOS_LGA_CAM_PARTS_H_

#include "hakios.lga_cam_rails.h"

enum lga_cam { LGA_CAM_MAIN, LGA_CAM_ULTRAWIDE, LGA_CAM_TELE, LGA_CAM_FRONT, LGA_CAMS };

enum lga_cam_act {
	LGA_CAM_END,
	LGA_CAM_SUPPLY,                         /* arg: enum lga_cam_rail */
	LGA_CAM_CLOCK,                          /* the sensor's 24.576 MHz, and its pad on it */
	LGA_CAM_LINK_FRONT,                     /* the front and the telephoto share one CSI-2 port: high is the front */
	LGA_CAM_LENS_RESET,                     /* the telephoto's lens chip out of reset */
	LGA_CAM_RESET,                          /* the sensor out of reset */
	LGA_CAM_ACTS
};

struct lga_cam_step {
	uint8_t act, arg;
	uint16_t us;
};

struct lga_cam_part {
	const char *name, *sensor;
	uint8_t bus, addr;
	uint8_t mclk;                           /* hakios.cpm_cam.h's number of its clock */
	uint8_t mclk_pad;                       /* LSIO_S */
	bool reset_lsioe;                       /* the reset pad's controller: LSIO_E, else LSIO_S */
	uint8_t reset_pad;
	uint8_t data_bytes;                     /* a register's width */
	uint16_t id_reg, id;
	uint16_t first_words_us;                /* 0: the sensor takes none */
	struct lga_cam_step up[13], down[13];
};

#define LGA_CAM_LENS_RESET_PAD  30              /* LSIO_S, the telephoto's lens chip */
#define LGA_CAM_LINK_PAD        10              /* LSIO_S, the switch in front of the shared CSI-2 port */

static inline const struct lga_cam_part *
lga_cam_part(unsigned cam)
{
#define S(rail, us) { LGA_CAM_SUPPLY, LGA_CAM_##rail, us }
	static const struct lga_cam_part parts[LGA_CAMS] = {
		[LGA_CAM_MAIN] = {
			.name = "main", .sensor = "Samsung GN8", .bus = 1, .addr = 0x10, .mclk = 2, .mclk_pad = 1,
			.reset_lsioe = false, .reset_pad = 13, .data_bytes = 2, .id_reg = 0x0000, .id = 0x08e8, .first_words_us = 10000,
			.up = { S(BB, 0), S(BUCK, 0), S(IO, 1000), S(VDIG, 0), S(VANA, 0), S(LDO4, 1000), S(LDO1, 1000),
				{ LGA_CAM_CLOCK, 0, 0 }, { LGA_CAM_RESET, 0, 10500 } },
			.down = { { LGA_CAM_RESET, 0, 1000 }, { LGA_CAM_CLOCK, 0, 0 }, S(LDO1, 1000), S(LDO4, 1000), S(VDIG, 1000),
				S(VANA, 1000), S(IO, 1000), S(BUCK, 2000), S(BB, 2000) },
		},
		[LGA_CAM_ULTRAWIDE] = {
			.name = "ultra-wide", .sensor = "Sony IMX712", .bus = 13, .addr = 0x1a, .mclk = 1, .mclk_pad = 0,
			.reset_lsioe = true, .reset_pad = 10, .data_bytes = 1, .id_reg = 0x0016, .id = 0x0712, .first_words_us = 0,
			.up = { S(BB, 0), S(BUCK, 0), S(IO, 1000), S(LDO6, 1000), S(LDO2, 1000), { LGA_CAM_CLOCK, 0, 10000 },
				{ LGA_CAM_RESET, 0, 1000 } },
			.down = { { LGA_CAM_RESET, 0, 1000 }, { LGA_CAM_CLOCK, 0, 0 }, S(LDO2, 0), S(LDO6, 0), S(IO, 0), S(BUCK, 2000),
				S(BB, 2000) },
		},
		[LGA_CAM_TELE] = {
			.name = "telephoto", .sensor = "Samsung 3J1", .bus = 3, .addr = 0x10, .mclk = 6, .mclk_pad = 5,
			.reset_lsioe = false, .reset_pad = 21, .data_bytes = 2, .id_reg = 0x0000, .id = 0x30a1, .first_words_us = 3000,
			.up = { S(BB, 0), S(BUCK, 0), S(IO, 1000), S(LDO7, 1000), S(LDO5, 1000), S(LDO4, 1000), S(LDO3, 1000),
				{ LGA_CAM_LENS_RESET, 0, 0 }, { LGA_CAM_CLOCK, 0, 10000 }, { LGA_CAM_RESET, 0, 2000 } },
			.down = { { LGA_CAM_RESET, 0, 1000 }, { LGA_CAM_CLOCK, 0, 0 }, { LGA_CAM_LENS_RESET, 0, 0 }, S(LDO3, 1000),
				S(LDO4, 1000), S(LDO5, 0), S(LDO7, 0), S(IO, 0), S(BUCK, 2000), S(BB, 2000) },
		},
		[LGA_CAM_FRONT] = {
			.name = "front", .sensor = "Samsung 3J1", .bus = 8, .addr = 0x10, .mclk = 3, .mclk_pad = 2,
			.reset_lsioe = true, .reset_pad = 6, .data_bytes = 2, .id_reg = 0x0000, .id = 0x30a1, .first_words_us = 3000,
			.up = { S(BB, 0), S(BUCK, 0), S(IO, 1000), S(SW1, 1000), S(SW2, 10000), { LGA_CAM_LINK_FRONT, 0, 0 },
				{ LGA_CAM_CLOCK, 0, 0 }, { LGA_CAM_RESET, 0, 2000 } },
			.down = { { LGA_CAM_RESET, 0, 1000 }, { LGA_CAM_CLOCK, 0, 0 }, { LGA_CAM_LINK_FRONT, 0, 0 }, S(SW2, 0), S(SW1, 0),
				S(IO, 0), S(BUCK, 2000), S(BB, 2000) },
		},
	};
#undef S
	return cam < LGA_CAMS ? &parts[cam] : NULL;
}

#endif /* _HAKIOS_LGA_CAM_PARTS_H_ */
