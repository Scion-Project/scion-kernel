/* SPDX-License-Identifier: MIT-0 */
/*
 * The lenses of the Pixel 10's cameras moved: three chips, one for each camera that focuses. The ultra-wide has none: it is
 * sharp from near to far.
 *
 *   main         LC898129DP, bus 1, 0x24: 16-bit registers of 32 bits, high byte first; focus and stabiliser in one
 *   telephoto    a SEM1215 kind, bus 3, 0x61: 16-bit registers of 8 bits; focus and stabiliser in one
 *   front        an AK73xx, bus 8, 0x0c: 8-bit registers of 8 bits
 *
 *   lga_lens_look()    the module's own two end positions, infinity and closest, read from its factory memory, and where
 *                      the lens is. Nothing is told to move; the main chip is given the address to read from
 *   lga_lens_on()      ... the lens driven, at infinity, and seen to have gone there
 *   lga_lens_to()      to a place of iOS's scale (sys/hakios.camera.h): LGA_LENS_FAR and below is infinity,
 *                      LGA_LENS_NEAR and above the closest, so no request leaves the travel the factory measured
 *   lga_lens_off()     back to infinity, let go, asleep
 *
 * The chips keep their settings, and their module's factory data, in memory of their own, which some of their registers
 * rewrite. So no register is written that is not in lga_lens_may(), with only the bits given there; the data port of the
 * main chip's memory (0x4000), the AK73xx's store command (0x03) and its lock (0xae) are not.
 *
 * The main camera's stabiliser is told to hold its lens in the middle, without correcting; otherwise it hangs. The
 * telephoto's is left alone: which of its modes holds the middle is not known.
 *
 * Plain C, run on a computer against a model of the three chips (tools/lga_lens_test.c). Sources: the chips' addresses and
 * buses are the phone's stock device tree's. Everything else (registers, waits, where the factory's numbers are) was read
 * from the phone's own camera library by a separate reader, who wrote the facts down; nobody who wrote this file has
 * opened it. What the reader could not prove is said where it is used. Not run on a phone.
 */
#ifndef _HAKIOS_LGA_LENS_H_
#define _HAKIOS_LGA_LENS_H_

#include "hakios.lga_cam_seq.h"

/* iOS's capture device searches from 16 to 768 (userland/src/camera_device.c, AF_NEAR and AF_FAR, named for the S9's lens) */
#define LGA_LENS_FAR            16u
#define LGA_LENS_NEAR           768u

#define LGA_LENS_POLL_US        5000u
#define LGA_LENS_READY_POLLS    20u             /* 100 ms, stock's longer limit */
#define LGA_LENS_MOVE_POLLS     40u             /* 200 ms for the first move, from wherever it hung */
#define LGA_LENS_LEAST_TRAVEL   64              /* less between the two ends is no travel */
#define LGA_LENS_REST_US        50000u          /* at infinity before it is let go, or it knocks */

struct lga_lens_chip {
	uint8_t bus, addr;
	uint8_t reg_bytes, data_bytes;
	uint8_t memory_addr;                    /* the factory memory's own address on the bus; 0: behind the chip */
	uint32_t wait_us;                       /* from its supplies to its first message */
	uint16_t most;                          /* the largest position believed */
	bool follows;                           /* where the lens is counts in the same numbers as where it is sent */
};

struct lga_lens {
	unsigned cam;
	const struct lga_lens_chip *chip;
	uint16_t far, near;                     /* the chip's positions at infinity and at the closest */
	uint16_t at;                            /* where it was last sent */
	uint32_t place;                         /* the same on iOS's scale */
	bool on;
};

/* NULL: the camera has no lens to move */
static inline const struct lga_lens_chip *
lga_lens_chip(unsigned cam)
{
	/*
	 * The main chip takes 16 bits; its hall sensor has 12, and more than that is not sent before a phone has shown it. The
	 * front's measured position is only said: how its two bytes lie is not known.
	 */
	static const struct lga_lens_chip main = { 1, 0x24, 2, 4, 0, 65000, 0xfff, true };
	static const struct lga_lens_chip tele = { 3, 0x61, 2, 1, 0, 75000, 0x3fff, true };
	static const struct lga_lens_chip front = { 8, 0x0c, 1, 1, 0x51, 12000, 0x3fff, false };
	return cam == LGA_CAM_MAIN ? &main : cam == LGA_CAM_TELE ? &tele : cam == LGA_CAM_FRONT ? &front : NULL;
}

/* main */
#define LGA_OIS_MEMORY_AT       0x3000          /* the address in the chip's memory that the next reads of the port give */
#define LGA_OIS_MEMORY          0x4000          /* ... four bytes a read. NEVER WRITTEN */
#define LGA_OIS_MODULE          0x84000u        /* the factory data, counted in pairs of bytes */
#define LGA_OIS_BUSY            0xf100
#define LGA_OIS_SERVO           0xf010          /* the low bits switch on, the high ones off */
#define LGA_OIS_SERVO_MIDDLE    3u
#define LGA_OIS_SERVO_FOCUS     4u
#define LGA_OIS_CORRECT         0xf012
#define LGA_OIS_TARGET          0xf01a
#define LGA_OIS_TARGET_FOCUS    0x20000u
#define LGA_OIS_HOLD            0xf01c
#define LGA_OIS_STANDBY         0xf01f
#define LGA_OIS_AT              0x0538
#define LGA_OIS_AT_V1           0x0548          /* an earlier kind of the chip has it here */
/* telephoto */
#define LGA_SEM_SERVO           0x0200
#define LGA_SEM_READY           0x0201
#define LGA_SEM_TARGET          0x0204          /* low byte, high byte; the high one is taken with the low one */
#define LGA_SEM_AT              0x0208
#define LGA_SEM_MONITOR         0x0b00
#define LGA_SEM_MODULE          0xc000
/* front */
#define LGA_AK_TARGET           0x00            /* 14 bits from the top of two bytes */
#define LGA_AK_MODE             0x02
#define LGA_AK_SLEEP            0x40
#define LGA_AK_AT               0x84
/* in every module's factory data, two bytes each, the high one first: looking up, forward, down */
#define LGA_LENS_ENDS           0x7b4           /* infinity's three, then the closest's three */
#define LGA_LENS_ENDS_BYTES     12

/* the bits of a register this driver may write, on that camera's chip */
static inline uint32_t
lga_lens_may(unsigned cam, uint16_t reg)
{
	static const struct { uint8_t cam; uint16_t reg; uint32_t bits; } may[] = {
		{ LGA_CAM_MAIN, LGA_OIS_MEMORY_AT, LGA_OIS_MODULE | 0xfff }, { LGA_CAM_MAIN, LGA_OIS_SERVO, 0x70007 },
		{ LGA_CAM_MAIN, LGA_OIS_CORRECT, 0 }, { LGA_CAM_MAIN, LGA_OIS_TARGET, LGA_OIS_TARGET_FOCUS | 0xfff },
		{ LGA_CAM_MAIN, LGA_OIS_HOLD, 1 }, { LGA_CAM_MAIN, LGA_OIS_STANDBY, 2 },
		{ LGA_CAM_TELE, LGA_SEM_SERVO, 1 }, { LGA_CAM_TELE, LGA_SEM_TARGET, 0xff }, { LGA_CAM_TELE, LGA_SEM_TARGET + 1, 0x3f },
		{ LGA_CAM_TELE, LGA_SEM_MONITOR, 1 },
		{ LGA_CAM_FRONT, LGA_AK_TARGET, 0xff }, { LGA_CAM_FRONT, LGA_AK_TARGET + 1, 0xfc }, { LGA_CAM_FRONT, LGA_AK_MODE, LGA_AK_SLEEP },
	};
	for (unsigned i = 0; i < sizeof(may) / sizeof(may[0]); i++) {
		if (may[i].cam == cam && may[i].reg == reg) {
			return may[i].bits | 0x80000000u;       /* no value has this bit: the register itself is allowed */
		}
	}
	return 0;
}

static inline const char *
lga_lens_wr(const struct lga_cam_board *b, unsigned cam, uint16_t reg, uint32_t value)
{
	const struct lga_lens_chip *c = lga_lens_chip(cam);
	const uint32_t may = lga_lens_may(cam, reg);
	uint8_t tx[6];
	unsigned n = 0;
	if (may == 0 || (value & ~(may & 0x7fffffffu)) != 0) {
		return "not a register of a lens chip this driver writes, or not that value";
	}
	for (unsigned i = c->reg_bytes; i-- > 0;) {
		tx[n++] = (uint8_t)(reg >> 8 * i);
	}
	for (unsigned i = c->data_bytes; i-- > 0;) {
		tx[n++] = (uint8_t)(value >> 8 * i);
	}
	return b->message(b->ctx, c->bus, c->addr, tx, n, NULL, 0);
}

static inline const char *
lga_lens_rd(const struct lga_cam_board *b, const struct lga_lens_chip *c, uint16_t reg, uint8_t *rx, size_t n)
{
	const uint8_t tx[2] = { (uint8_t)(c->reg_bytes == 2 ? reg >> 8 : reg), (uint8_t)reg };
	return b->message(b->ctx, c->bus, c->addr, tx, c->reg_bytes, rx, n);
}

static inline const char *
lga_ois_rd(const struct lga_cam_board *b, const struct lga_lens_chip *c, uint16_t reg, uint32_t *value)
{
	uint8_t rx[4] = { 0 };
	const char *why = lga_lens_rd(b, c, reg, rx, sizeof(rx));
	*value = (uint32_t)rx[0] << 24 | (uint32_t)rx[1] << 16 | (uint32_t)rx[2] << 8 | rx[3];
	return why;
}

/* the chip takes a command: asked before each one, as stock does */
static inline const char *
lga_lens_ready(const struct lga_cam_board *b, const struct lga_lens *l)
{
	const char *why = NULL;
	if (l->cam == LGA_CAM_FRONT) {
		return NULL;                            /* nothing to ask */
	}
	for (unsigned i = 0; why == NULL && i <= LGA_LENS_READY_POLLS; i++) {
		uint32_t busy = 1;
		uint8_t ready = 0;
		if (i != 0) {
			b->power->wait_us(b->power->ctx, LGA_LENS_POLL_US);
		}
		if (l->cam == LGA_CAM_MAIN) {
			why = lga_ois_rd(b, l->chip, LGA_OIS_BUSY, &busy);
		} else {
			why = lga_lens_rd(b, l->chip, LGA_SEM_READY, &ready, 1);
			busy = ready != 1;
		}
		if (why == NULL && busy == 0) {
			return NULL;
		}
	}
	return why != NULL ? why : "the lens chip does not get ready";
}

/* a command to the main chip, once it takes one */
static inline const char *
lga_lens_tell(const struct lga_cam_board *b, const struct lga_lens *l, uint16_t reg, uint32_t value)
{
	const char *why = lga_lens_ready(b, l);
	return why != NULL ? why : lga_lens_wr(b, l->cam, reg, value);
}

/* the factory's six positions as they lie in the module's memory */
static inline const char *
lga_lens_ends_read(const struct lga_cam_board *b, unsigned cam, uint8_t raw[LGA_LENS_ENDS_BYTES])
{
	const struct lga_lens_chip *c = lga_lens_chip(cam);
	const char *why;
	if (cam == LGA_CAM_FRONT) {
		const uint8_t tx[2] = { LGA_LENS_ENDS >> 8, LGA_LENS_ENDS & 0xff };
		return b->message(b->ctx, c->bus, c->memory_addr, tx, 2, raw, LGA_LENS_ENDS_BYTES);
	}
	if (cam == LGA_CAM_TELE) {
		return lga_lens_rd(b, c, LGA_SEM_MODULE + LGA_LENS_ENDS, raw, LGA_LENS_ENDS_BYTES);
	}
	why = lga_lens_wr(b, cam, LGA_OIS_MEMORY_AT, LGA_OIS_MODULE + LGA_LENS_ENDS / 2);
	for (unsigned at = 0; why == NULL && at < LGA_LENS_ENDS_BYTES; at += 4) {
		why = lga_lens_rd(b, c, LGA_OIS_MEMORY, raw + at, 4);
	}
	return why;
}

/* one end of the three it was measured in: forward, else up, else down, as stock; 0xffff was never written. `swap`: each four
 * bytes the other way round */
static inline uint16_t
lga_lens_end(const uint8_t *raw, unsigned first, unsigned swap)
{
	static const uint8_t order[3] = { 1, 0, 2 };
	uint16_t v = 0xffff;
	for (unsigned i = 0; v == 0xffff && i < 3; i++) {
		const unsigned at = 2 * (first + order[i]);
		v = (uint16_t)(raw[at ^ swap] << 8 | raw[(at + 1) ^ swap]);
	}
	return v;
}

static inline bool
lga_lens_travel(const struct lga_lens_chip *c, uint16_t far, uint16_t near)
{
	const int way = (int)near - (int)far;
	return far != 0 && near != 0 && far <= c->most && near <= c->most && (way >= LGA_LENS_LEAST_TRAVEL || way <= -LGA_LENS_LEAST_TRAVEL);
}

/*
 * The two ends of the travel; false when they are none. In which order the main chip gives the four bytes of a word the reader
 * could not tell: as they come if that makes a travel, else turned round.
 */
static inline bool
lga_lens_ends(struct lga_lens *l, const uint8_t raw[LGA_LENS_ENDS_BYTES])
{
	for (unsigned swap = 0; swap <= (l->cam == LGA_CAM_MAIN ? 3u : 0u); swap += 3) {
		l->far = lga_lens_end(raw, 0, swap);
		l->near = lga_lens_end(raw, 3, swap);
		if (lga_lens_travel(l->chip, l->far, l->near)) {
			return true;
		}
	}
	return false;
}

/* where the lens is, by the chip's own sensor; for the front its two bytes as they come */
static inline const char *
lga_lens_where(const struct lga_cam_board *b, const struct lga_lens *l, uint16_t *is)
{
	uint8_t rx[2] = { 0 };
	const char *why;
	if (l->cam == LGA_CAM_MAIN) {
		uint32_t v;
		why = lga_ois_rd(b, l->chip, LGA_OIS_AT, &v);
		*is = (uint16_t)v;
		return why;
	}
	why = lga_lens_rd(b, l->chip, l->cam == LGA_CAM_TELE ? LGA_SEM_AT : LGA_AK_AT, rx, 2);
	*is = (uint16_t)(l->cam == LGA_CAM_TELE ? rx[1] << 8 | rx[0] : rx[0] << 8 | rx[1]);
	return why;
}

/* the camera has power, and its sensor has answered; *l is filled in. The first message waits as long as the chip needs */
static inline const char *
lga_lens_look(const struct lga_cam_board *b, unsigned cam, struct lga_lens *l, uint8_t raw[LGA_LENS_ENDS_BYTES])
{
	const char *why;
	*l = (struct lga_lens){ .cam = cam, .chip = lga_lens_chip(cam), .place = LGA_LENS_FAR };
	for (unsigned i = 0; i < LGA_LENS_ENDS_BYTES; i++) {
		raw[i] = 0xff;
	}
	if (l->chip == NULL) {
		return "this camera has no lens to move";
	}
	b->power->wait_us(b->power->ctx, l->chip->wait_us);
	why = lga_lens_ready(b, l);
	if (why == NULL) {
		why = lga_lens_ends_read(b, cam, raw);
	}
	return why != NULL || lga_lens_ends(l, raw) ? why : "the factory's two ends of the lens's travel are not believable";
}

/* wherever it is asked to be: no further than either end */
static inline const char *
lga_lens_send(const struct lga_cam_board *b, struct lga_lens *l, int asked)
{
	const uint16_t least = l->far < l->near ? l->far : l->near, most = l->far < l->near ? l->near : l->far;
	const uint16_t to = asked < least ? least : asked > most ? most : (uint16_t)asked;
	const char *why;
	if (l->cam == LGA_CAM_MAIN) {
		why = lga_lens_tell(b, l, LGA_OIS_TARGET, LGA_OIS_TARGET_FOCUS | to);
	} else if (l->cam == LGA_CAM_TELE) {
		why = lga_lens_wr(b, l->cam, LGA_SEM_TARGET, to & 0xff);
		if (why == NULL) {
			why = lga_lens_wr(b, l->cam, LGA_SEM_TARGET + 1, to >> 8);
		}
	} else {
		why = lga_lens_wr(b, l->cam, LGA_AK_TARGET, to >> 6);
		if (why == NULL) {
			why = lga_lens_wr(b, l->cam, LGA_AK_TARGET + 1, (to & 0x3fu) << 2);
		}
	}
	if (why == NULL) {
		l->at = to;
	}
	return why;
}

/* the chip's position for a place of iOS's scale, 0 to 1023; past the two ends for one past them */
static inline int
lga_lens_position(const struct lga_lens *l, uint32_t place)
{
	return l->far + ((int)l->near - l->far) * ((int)place - (int)LGA_LENS_FAR) / (int)(LGA_LENS_NEAR - LGA_LENS_FAR);
}

static inline const char *
lga_lens_to(const struct lga_cam_board *b, struct lga_lens *l, uint32_t place)
{
	const uint32_t in = place < 1023 ? place : 1023;
	const char *why = l->on ? lga_lens_send(b, l, lga_lens_position(l, in)) : "the lens is not driven";
	if (why == NULL) {
		l->place = in;
	}
	return why;
}

/* safe whatever is on: the lens to infinity if it was driven, let go, asleep; the first complaint, none stops it */
static inline const char *
lga_lens_off(const struct lga_cam_board *b, struct lga_lens *l)
{
	const char *first = NULL, *why;
#define KEEP(what) do { why = what; first = first != NULL ? first : why; } while (0)
	if (l->chip == NULL) {
		return NULL;
	}
	if (l->on) {
		KEEP(lga_lens_send(b, l, l->far));
		b->power->wait_us(b->power->ctx, LGA_LENS_REST_US);
	}
	l->on = false;
	if (l->cam == LGA_CAM_MAIN) {
		KEEP(lga_lens_tell(b, l, LGA_OIS_SERVO, LGA_OIS_SERVO_FOCUS << 16));
		KEEP(lga_lens_tell(b, l, LGA_OIS_SERVO, LGA_OIS_SERVO_MIDDLE << 16));
		KEEP(lga_lens_tell(b, l, LGA_OIS_STANDBY, 2));
	} else if (l->cam == LGA_CAM_TELE) {
		KEEP(lga_lens_wr(b, l->cam, LGA_SEM_SERVO, 0));
	} else {
		KEEP(lga_lens_wr(b, l->cam, LGA_AK_MODE, LGA_AK_SLEEP));
	}
#undef KEEP
	return first;
}

/* the lens has come within an eighth of its travel of where it was sent, by the chip's own sensor */
static inline const char *
lga_lens_there(const struct lga_cam_board *b, const struct lga_lens *l, uint16_t *is)
{
	const int travel = (int)l->near - (int)l->far, near_enough = (travel < 0 ? -travel : travel) / 8;
	const char *why = NULL;
	for (unsigned i = 0; why == NULL && i < LGA_LENS_MOVE_POLLS; i++) {
		b->power->wait_us(b->power->ctx, LGA_LENS_POLL_US);
		why = lga_lens_where(b, l, is);
		const int off = (int)*is - (int)l->at;
		if (why == NULL && (!l->chip->follows || (off <= near_enough && off >= -near_enough))) {
			return NULL;
		}
	}
	return why != NULL ? why : "the lens did not go where it was sent";
}

/* after lga_lens_look() found the ends. On failure everything is let go again; *is is where the lens was last seen */
static inline const char *
lga_lens_on(const struct lga_cam_board *b, struct lga_lens *l, uint16_t *is)
{
	const char *why;
	*is = 0;
	if (l->chip == NULL || !lga_lens_travel(l->chip, l->far, l->near)) {
		return "the lens's travel is not known";
	}
	if (l->cam == LGA_CAM_MAIN) {
		static const struct { uint16_t reg; uint8_t value; } order[] = {
			{ LGA_OIS_STANDBY, 0 }, { LGA_OIS_SERVO, LGA_OIS_SERVO_MIDDLE }, { LGA_OIS_CORRECT, 0 }, { LGA_OIS_HOLD, 1 },
			{ LGA_OIS_SERVO, LGA_OIS_SERVO_FOCUS },
		};
		why = NULL;
		for (unsigned i = 0; why == NULL && i < sizeof(order) / sizeof(order[0]); i++) {
			why = lga_lens_tell(b, l, order[i].reg, order[i].value);
		}
	} else if (l->cam == LGA_CAM_TELE) {
		why = lga_lens_wr(b, l->cam, LGA_SEM_SERVO, 1);
		if (why == NULL) {
			why = lga_lens_wr(b, l->cam, LGA_SEM_MONITOR, 1);
		}
	} else {
		why = lga_lens_wr(b, l->cam, LGA_AK_MODE, 0);
	}
	if (why == NULL) {
		why = lga_lens_send(b, l, l->far);
	}
	if (why == NULL) {
		why = lga_lens_there(b, l, is);
	}
	if (why != NULL) {
		(void)lga_lens_off(b, l);
		return why;
	}
	l->on = true;
	l->place = LGA_LENS_FAR;
	return NULL;
}

#endif /* _HAKIOS_LGA_LENS_H_ */
