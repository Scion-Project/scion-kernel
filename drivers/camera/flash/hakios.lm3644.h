/*
 * Texas Instruments' LM3644, a flash LED driver with two LED outputs on I2C (the Pixel 10's and Pixel 10 Pro's
 * camera flash, at 0x63), as a flashlight: in plain C with no kernel headers, so that tools/lm3644_test.c runs it
 * against a model of the chip on a computer (tools/lm3644-test.sh). It keeps no state and says nothing; the phone's
 * driver gives it the chip's registers (struct lm3644) and holds the chip's enable pin.
 *
 *   lm3644_look()    what chip it is and how it stands. Reads only; reading the two flag registers clears them,
 *                    which is how the chip means them to be read
 *   lm3644_code()    the torch code for a current, never above it
 *   lm3644_light()   both LEDs' or one LED's torch current set, then torch mode; read back; the flags looked at
 *   lm3644_dark()    standby
 *
 * The registers (the chip's data sheet, SNVSA52):
 *   0x01 enable     7 the TX pin (1 at reset), 5 strobe, 4 torch pin, 3:2 mode (0 standby, 1 IR, 2 torch, 3 flash),
 *                   1 LED2, 0 LED1. 0x80 at reset
 *   0x05 LED1 torch 7: LED2's current follows LED1's (1 at reset); 6:0 the code
 *   0x06 LED2 torch 6:0 the code
 *   0x0a flags 1    0 flash time-out, 1 under-voltage, 2 thermal shutdown, 3 current limit, 4 LED2 short,
 *                   5 LED1 short, 6 output short, 7 TX. A fault puts the chip in standby until the flags are read
 *   0x0b flags 2    0 too hot (TEMP), 1 over-voltage, 2 input voltage monitor, 3 and 4 the thermistor open, short
 *   0x0c device     0x02 the LM3644, 0x04 the LM3644TT
 * A torch code is 0.977 mA + 1.4 mA a step on the LM3644 and twice that on the TT.
 *
 * Every write goes through lm3644_put(), which takes three registers alone and of the enable register only standby
 * and torch mode with the TX bit as at reset: never flash mode (up to 1.5 A an LED for a moment), never IR mode,
 * never the strobe or torch pins, never the software reset, and never a torch current above LM3644_UA_MAX an LED.
 * The torch has no time-out of the chip's own: how long it is lit is the caller's to bound; the enable pin low puts
 * it out whatever the registers say.
 *
 * Sources: the data sheet for the registers and currents. That the Pixel's chip answers with 0x02 or 0x04 and lights
 * from the reset state by these writes at code 8: Anders Madsen's Pixel 10 Pro port (MIT; NOTICE), facts from its
 * notes, no code. Written for Scion. Not yet run on a phone.
 */
#ifndef _HAKIOS_LM3644_H_
#define _HAKIOS_LM3644_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LM3644_ADDR             0x63
#define LM3644_ENABLE           0x01
#define   LM3644_EN_TX          0x80
#define   LM3644_EN_TORCH       0x08            /* mode 2 in bits 3:2 */
#define   LM3644_EN_MODE_MASK   0x0c
#define   LM3644_EN_LED1        0x01
#define   LM3644_EN_LED2        0x02
#define   LM3644_EN_RESET       0x80            /* the register after reset: standby */
#define LM3644_TORCH1           0x05
#define   LM3644_TORCH_FOLLOW   0x80
#define LM3644_TORCH2           0x06
#define LM3644_FLAGS1           0x0a
#define   LM3644_F1_FAULT       0x76            /* under-voltage, thermal shutdown, a short: the light is not on */
#define LM3644_FLAGS2           0x0b
#define   LM3644_F2_FAULT       0x03            /* too hot, over-voltage */
#define LM3644_DEVICE           0x0c
#define   LM3644_IS_LM3644      0x02
#define   LM3644_IS_LM3644TT    0x04
#define LM3644_CODE_MASK        0x7f
#define LM3644_UA_MAX           100000u         /* the most this driver ever asks of one LED: 100 mA */
#define LM3644_LEDS             (LM3644_EN_LED1 | LM3644_EN_LED2)

struct lm3644 {
	/* one register; NULL when done, else why not */
	const char *(*rd)(void *ctx, uint8_t reg, uint8_t *value);
	const char *(*wr)(void *ctx, uint8_t reg, uint8_t value);
	void *ctx;
};

struct lm3644_state {
	uint8_t device, enable, torch1, torch2, flags1, flags2;
	bool tt;                                /* the LM3644TT: twice the current a step */
};

/* an LED's torch current for a code, in microamperes */
static inline uint32_t
lm3644_ua(bool tt, uint8_t code)
{
	return ((uint32_t)(code & LM3644_CODE_MASK) * 1400u + 977u) * (tt ? 2u : 1u);
}

/* the highest code whose current is not above ua (and not above LM3644_UA_MAX); -1 if even code 0 is */
static inline int
lm3644_code(bool tt, uint32_t ua)
{
	int code = -1;
	if (ua > LM3644_UA_MAX) {
		ua = LM3644_UA_MAX;
	}
	for (int c = 0; c <= LM3644_CODE_MASK && lm3644_ua(tt, (uint8_t)c) <= ua; c++) {
		code = c;
	}
	return code;
}

/* whether this driver writes that value to that register on that chip */
static inline bool
lm3644_may_put(bool tt, uint8_t reg, uint8_t value)
{
	switch (reg) {
	case LM3644_ENABLE:
		return value == LM3644_EN_RESET || ((value & ~LM3644_LEDS) == (LM3644_EN_TX | LM3644_EN_TORCH) && (value & LM3644_LEDS) != 0);
	case LM3644_TORCH1:
	case LM3644_TORCH2:
		return (value & LM3644_TORCH_FOLLOW) == 0 && lm3644_ua(tt, value) <= LM3644_UA_MAX;
	default:
		return false;
	}
}

static inline const char *
lm3644_put(const struct lm3644 *l, bool tt, uint8_t reg, uint8_t value)
{
	if (!lm3644_may_put(tt, reg, value)) {
		return "not a write this driver makes to the flash chip";
	}
	return l->wr(l->ctx, reg, value);
}

/* NULL with the chip known and its state filled in, else why not. */
static inline const char *
lm3644_look(const struct lm3644 *l, struct lm3644_state *s)
{
	const char *why = l->rd(l->ctx, LM3644_DEVICE, &s->device);
	if (why != NULL) {
		return why;
	}
	if (s->device != LM3644_IS_LM3644 && s->device != LM3644_IS_LM3644TT) {
		return "the chip at the flash's address is not an LM3644";
	}
	s->tt = s->device == LM3644_IS_LM3644TT;
	if ((why = l->rd(l->ctx, LM3644_ENABLE, &s->enable)) != NULL || (why = l->rd(l->ctx, LM3644_TORCH1, &s->torch1)) != NULL ||
	    (why = l->rd(l->ctx, LM3644_TORCH2, &s->torch2)) != NULL || (why = l->rd(l->ctx, LM3644_FLAGS1, &s->flags1)) != NULL) {
		return why;
	}
	return l->rd(l->ctx, LM3644_FLAGS2, &s->flags2);
}

/* standby: both LEDs out. The currents are left as they are. */
static inline const char *
lm3644_dark(const struct lm3644 *l)
{
	return lm3644_put(l, false, LM3644_ENABLE, LM3644_EN_RESET);
}

/*
 * The LEDs of leds (LM3644_EN_LED1, _LED2 or both) lit at a code, from standby. NULL when the chip reads back as
 * lit and reports no fault, else why not, with the chip put back in standby.
 */
static inline const char *
lm3644_light(const struct lm3644 *l, const struct lm3644_state *s, uint8_t leds, uint8_t code)
{
	uint8_t want = (uint8_t)(LM3644_EN_TX | LM3644_EN_TORCH | (leds & LM3644_LEDS)), got = 0, f1 = 0, f2 = 0;
	const char *why;

	if ((leds & LM3644_LEDS) == 0 || (leds & ~LM3644_LEDS) != 0) {
		return "no such LED of the flash chip";
	}
	/* from standby only: whatever was lit before is out before a current changes */
	if ((why = lm3644_dark(l)) != NULL) {
		return why;
	}
	/* both currents, also of an LED that stays out, so that neither follows the other nor keeps an old code */
	if ((why = lm3644_put(l, s->tt, LM3644_TORCH1, code)) == NULL && (why = lm3644_put(l, s->tt, LM3644_TORCH2, code)) == NULL) {
		why = lm3644_put(l, s->tt, LM3644_ENABLE, want);
	}
	if (why == NULL && (why = l->rd(l->ctx, LM3644_ENABLE, &got)) == NULL && got != want) {
		why = "the flash chip did not keep torch mode";
	}
	if (why == NULL && (why = l->rd(l->ctx, LM3644_FLAGS1, &f1)) == NULL && (why = l->rd(l->ctx, LM3644_FLAGS2, &f2)) == NULL &&
	    ((f1 & LM3644_F1_FAULT) != 0 || (f2 & LM3644_F2_FAULT) != 0)) {
		why = "the flash chip reports a fault";
	}
	if (why != NULL) {
		(void)lm3644_dark(l);
	}
	return why;
}

#endif /* _HAKIOS_LM3644_H_ */
