/* SPDX-License-Identifier: MIT-0 */
/*
 * The front end of the Pixel 10's picture path (the Tensor G5's "ISP FE"): its registers' places, the one door through
 * which this driver writes them, and the reset after power-up and before power-down. The PHYs and hosts of the camera
 * links lie in the same window (LGA_FE_LINKS), and so does the SMMU in front of its memory writes.
 *
 * No firmware runs in it: everything here is written by the processor, as stock does.
 *
 * lga_fe_put() writes only inside the blocks named in lga_fe_may_write(). Anything else is left out and remembered in
 * `stray`, which the callers look at before they believe a run.
 *
 * Plain C; tools/lga_cam_raw_test.c runs it against a model of the block (tools/lga-cam-raw-test.sh).
 *
 * Sources: the block's place, its size and its SMMU: the stock device tree (GPL-2.0, read for facts). The registers and
 * the order of the reset: read from the phone's own camera library by a separate reader, who wrote the facts down; nobody
 * who wrote this file has opened it. Not run on a phone.
 */
#ifndef _HAKIOS_LGA_FE_H_
#define _HAKIOS_LGA_FE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LGA_FE_PA               0x0f000000ULL
#define LGA_FE_SIZE             0x01000000u
#define LGA_FE_LINKS            0x00800000u     /* PHYs and hosts of the links, 2 MB */
#define LGA_FE_SMMU             0x00d00000u     /* an Arm SMMUv3 */

struct lga_fe {
	uint32_t (*rd)(void *ctx, uint32_t at);         /* offsets in the window */
	void (*wr)(void *ctx, uint32_t at, uint32_t value);
	void (*wait_us)(void *ctx, uint32_t us);
	void *ctx;
	uint32_t stray;                                 /* the last write that was left out; 0 none */
};

static inline bool
lga_fe_may_write(uint32_t at)
{
	static const struct { uint32_t from, to; } blocks[] = {
		{ LGA_FE_LINKS + 0x000000, LGA_FE_LINKS + 0x100000 },   /* the PHYs and the hosts */
		{ 0xa40000, 0xa40040 },                                 /* the receiver's reset */
		{ 0xa47000, 0xa480a0 },                                 /* what its streams share */
		{ 0xa49000, 0xa50000 },                                 /* its seven image streams */
		{ 0xa70000, 0xa70700 },                                 /* ... and their picture generators */
		{ 0xb80000, 0xbd0000 },                                 /* five units behind it: only their reset is used */
		{ 0xc41000, 0xc41014 },                                 /* resets, isolation */
	};
	for (unsigned i = 0; (at & 3) == 0 && i < sizeof(blocks) / sizeof(blocks[0]); i++) {
		if (at >= blocks[i].from && at < blocks[i].to) {
			return true;
		}
	}
	return false;
}

static inline void
lga_fe_put(struct lga_fe *fe, uint32_t at, uint32_t value)
{
	if (lga_fe_may_write(at)) {
		fe->wr(fe->ctx, at, value);
	} else {
		fe->stray = at;
	}
}

/* true once `reg & mask` is `want`, looked at every 100 us for at most `ms` */
static inline bool
lga_fe_becomes(struct lga_fe *fe, uint32_t at, uint32_t mask, uint32_t want, uint32_t ms)
{
	for (uint32_t tries = ms * 10; ; tries--) {
		if ((fe->rd(fe->ctx, at) & mask) == want) {
			return true;
		}
		if (tries == 0) {
			return false;
		}
		fe->wait_us(fe->ctx, 100);
	}
}

#define LGA_FE_CSIS_WHAT        0xa40008u       /* what of the receiver is reset */
#define LGA_FE_CSIS_RESET       0xa40010u
#define LGA_FE_CSIS_BUSY        0xa4003cu       /* bit 0 */
#define LGA_FE_UNIT(i)          (0xb80000u + 0x10000u * (i))
#define LGA_FE_UNITS            5
#define  LGA_FE_UNIT_WHAT       0x08u
#define  LGA_FE_UNIT_RESET      0x10u
#define  LGA_FE_UNIT_BUSY       0x3cu           /* bits 0, 1 */
#define LGA_FE_BUS              0xc41000u
#define  LGA_FE_BUS_IS          0x46u           /* the translation unit's bus: stock's value, taken as it is */
#define LGA_FE_CLOCKS           0xc41004u       /* bits 0 and 4: the clocks stay on (inferred from when stock sets them) */
#define LGA_FE_OPEN             0xc41010u       /* 1: nothing is held between the links' hosts and the receiver */

#define LGA_FE_PHY_CONTROL(i)   (LGA_FE_LINKS + 0x18000u + 0x20000u * (i))      /* eight; bits 0, 1: it runs */
#define LGA_FE_PHYS             8
#define LGA_FE_HOST(i)          (LGA_FE_LINKS + 0x3c000u + 0x40000u * ((i) / 2) + 0x1000u * ((i) % 2))   /* eight */
#define LGA_FE_HOSTS            8

static inline const char *
lga_fe_reset(struct lga_fe *fe)
{
	for (unsigned i = 0; i < LGA_FE_PHYS; i++) {
		lga_fe_put(fe, LGA_FE_PHY_CONTROL(i), fe->rd(fe->ctx, LGA_FE_PHY_CONTROL(i)) & ~3u);
	}
	for (unsigned i = 0; i < LGA_FE_HOSTS; i++) {
		lga_fe_put(fe, LGA_FE_HOST(i) + 0x824, 1);
		lga_fe_put(fe, LGA_FE_HOST(i) + 0x010, 3);
		lga_fe_put(fe, LGA_FE_HOST(i) + 0x00c, 1);
	}
	lga_fe_put(fe, LGA_FE_CLOCKS, fe->rd(fe->ctx, LGA_FE_CLOCKS) & ~1u);
	for (unsigned i = 0; i < LGA_FE_UNITS; i++) {
		lga_fe_put(fe, LGA_FE_UNIT(i) + LGA_FE_UNIT_WHAT, 7);
		lga_fe_put(fe, LGA_FE_UNIT(i) + LGA_FE_UNIT_RESET, 1);
		if (!lga_fe_becomes(fe, LGA_FE_UNIT(i) + LGA_FE_UNIT_BUSY, 3, 0, 20)) {
			return "a unit behind the cameras' receiver did not finish its reset";
		}
	}
	lga_fe_put(fe, LGA_FE_CSIS_WHAT, 0xf);
	lga_fe_put(fe, LGA_FE_CSIS_RESET, 1);
	if (!lga_fe_becomes(fe, LGA_FE_CSIS_BUSY, 1, 0, 120)) {
		return "the cameras' receiver did not finish its reset";
	}
	lga_fe_put(fe, LGA_FE_CLOCKS, fe->rd(fe->ctx, LGA_FE_CLOCKS) | 0x11);
	return NULL;
}

/* after power-up: reset, then open for pictures */
static inline const char *
lga_fe_open(struct lga_fe *fe)
{
	const char *why = lga_fe_reset(fe);
	if (why == NULL) {
		lga_fe_put(fe, LGA_FE_OPEN, 1);
		lga_fe_put(fe, LGA_FE_BUS, LGA_FE_BUS_IS);
	}
	return why;
}

/* before power-down, with every stream and link stopped: nothing of it writes memory any more */
static inline const char *
lga_fe_close(struct lga_fe *fe)
{
	const char *why = lga_fe_reset(fe);
	lga_fe_put(fe, LGA_FE_OPEN, 0);
	return why;
}

#endif /* _HAKIOS_LGA_FE_H_ */
