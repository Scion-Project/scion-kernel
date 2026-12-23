/* SPDX-License-Identifier: MIT-0 */
/*
 * What the AoC's firmware is told when it starts: a block of keys and values at the start of its shared memory, read by it
 * once and then written over with its own tables. The phone's identity in it is the board's kind and the chip's, never
 * anything that tells one phone from another. Plain C with no kernel headers (tools/lga-aoc-test.sh).
 *
 * Google's driver sends these 28, in this order, and so does this one. Each value is what that driver sends on this phone:
 *   the board           the phone's device tree overlays (dtbo, all nine for "FL5": 0x70303, revision 0x10000)
 *   the chip            revision (major << 4 | minor) and product from the device tree's "soc_compatible" B0: 1.0, 5
 *   GNSS                2, the overlay's gnss-type
 *   Wi-Fi, Bluetooth    0: the tree has no wifi-chip and no bt-chip
 *   voltage             1. The tree has no force-vnom, and the driver takes "not there" (all ones) for "not zero"
 *   MIF during a call   1: Android's daemon sets it before every start (read from the phone's own bin/aocd, by a separate
 *                       reader; docs/pixel10-aoc.md)
 *   two sound heaps     address 0 with their sizes: the tree has no mmap-use-kernel-heap, so the driver knows no address for
 *                       them until the firmware runs
 * The Pixel 10 Pro's port sent 0 for the chip, the voltage and the call, and addresses for the two heaps, and its AoC was
 * let start and never spoke. The Pixel 10 Pro Fold's Linux, whose AoC runs, sends the chip and the voltage as here, 0 for
 * the call and addresses for the heaps: the last two are not what kept the 10 Pro's silent (docs/pixel10-aoc.md).
 *
 * Sources, read for the facts, no code taken: aoc.c and aoc.h (GPL-2.0, as hakios.aoc_image.h says).
 */
#ifndef _HAKIOS_AOC_PARAMS_H_
#define _HAKIOS_AOC_PARAMS_H_

#include <stdint.h>
#include "hakios.aoc_image.h"

#define AOC_PARAMS_MAGIC        0x0a0cda7au
#define AOC_PARAMS              28u
#define AOC_PARAMS_BYTES        (12u + 12u * AOC_PARAMS)

/* two heaps at the end of the memory, the last first; the firmware is told their places */
#define AOC_HEAP_TPU_SIZE       0x00020000u
#define AOC_HEAP_SENSOR_SIZE    0x00400000u
#define AOC_HEAP_TPU            (AOC_MEMORY_SIZE - AOC_HEAP_TPU_SIZE)
#define AOC_HEAP_SENSOR         (AOC_HEAP_TPU - AOC_HEAP_SENSOR_SIZE)
/* what is the shared memory's: from the image's end to the heaps */
#define AOC_SHARED_END          AOC_HEAP_SENSOR

struct aoc_param {
	uint32_t key, value;
};

static inline void
aoc_params_list(struct aoc_param p[AOC_PARAMS], uint32_t seed)
{
	const struct aoc_param list[AOC_PARAMS] = {
		{ 0x1001, 0x00070303 },                                 /* the board: frankel */
		{ 0x1002, 0x00010000 },                                 /* its revision */
		{ 0x1003, 0 },                                          /* its SRAM was repaired */
		{ 0x1005, AOC_MEMORY_PA },
		{ 0x1006, AOC_MEMORY_SIZE },
		{ 0x1007, AOC_MEMORY_SEEN + AOC_HEAP_SENSOR },
		{ 0x1008, AOC_HEAP_SENSOR_SIZE },
		{ 0x100c, 0 },                                          /* the playback heap */
		{ 0x100d, 0x4000 },
		{ 0x100e, 0 },                                          /* the capture heap */
		{ 0x100f, 0x10000 },
		{ 0x101b, AOC_MEMORY_SEEN + AOC_HEAP_TPU },
		{ 0x101c, AOC_HEAP_TPU_SIZE },
		{ 0x1009, 1 },                                          /* the nominal voltage */
		{ 0x100a, 0 },                                          /* its monitor mode off */
		{ 0x100b, 0 },                                          /* its serial port */
		{ 0x1010, 0 },                                          /* ultrasound from the speaker */
		{ 0x1011, seed },
		{ 0x1012, 0x10 },                                       /* the chip's revision */
		{ 0x1013, 0 },                                          /* its type */
		{ 0x1014, 2 },                                          /* GNSS */
		{ 0x1015, 1 },                                          /* MIF let go during a call */
		{ 0x1016, 5 },                                          /* the chip's product */
		{ 0x1017, 0 },                                          /* Wi-Fi */
		{ 0x1018, 0 },                                          /* Bluetooth */
		{ 0x1019, 0 },                                          /* the context hub's heap */
		{ 0x101a, 0 },
		{ 0x101d, 1 },                                          /* the security processor loaded it */
	};

	for (uint32_t i = 0; i < AOC_PARAMS; i++) {
		p[i] = list[i];
	}
}

static inline void
aoc_put32(volatile uint8_t *at, uint32_t v)
{
	*(volatile uint32_t *)at = v;
}

/* the block, the magic last. `at` is at the start of a page */
static inline void
aoc_params_write(volatile uint8_t *at, uint32_t seed)
{
	struct aoc_param p[AOC_PARAMS];

	aoc_params_list(p, seed);
	aoc_put32(at + 4, AOC_PARAMS);
	aoc_put32(at + 8, AOC_PARAMS_BYTES);
	for (uint32_t i = 0; i < AOC_PARAMS; i++) {
		aoc_put32(at + 12 + 12 * i, p[i].key);
		aoc_put32(at + 16 + 12 * i, 4);                 /* a value's length */
		aoc_put32(at + 20 + 12 * i, p[i].value);
	}
	aoc_put32(at, AOC_PARAMS_MAGIC);
}

#endif /* _HAKIOS_AOC_PARAMS_H_ */
