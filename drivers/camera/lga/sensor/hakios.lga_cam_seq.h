/* SPDX-License-Identifier: MIT-0 */
/*
 * One of the Pixel 10's cameras powered up in its steps (hakios.lga_cam_parts.h), its sensor asked who it is, and powered
 * down in its own order. What was done is remembered step by step, so a camera whose power-up stops half-way is taken
 * down by the same list, leaving out what never went on.
 *
 *   lga_cam_up()     NULL with the sensor out of reset, else why not, and everything this camera had on is off again
 *   lga_cam_down()   the first complaint, if there was one; none of them stops it
 *   lga_cam_ask()    the sensor's number read; for a Samsung sensor after its first two words
 *
 * Plain C; tools/lga_cam_test.c runs it against a model of the supplies, the pads and the sensors, which notes any step
 * out of the stock order (tools/lga-cam-test.sh). Not yet run on a phone.
 */
#ifndef _HAKIOS_LGA_CAM_SEQ_H_
#define _HAKIOS_LGA_CAM_SEQ_H_

#include "hakios.lga_cam_parts.h"

struct lga_cam_board {
	/* each NULL when done, else why not. `on`: the reset released, the clock running, the switch to the front */
	const char *(*reset)(void *ctx, const struct lga_cam_part *part, bool on);
	const char *(*clock)(void *ctx, const struct lga_cam_part *part, bool on);
	const char *(*lens_reset)(void *ctx, bool on);
	const char *(*link_front)(void *ctx, bool on);
	/* a message to a sensor: bytes written, then bytes read */
	const char *(*message)(void *ctx, uint8_t bus, uint8_t addr, const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx);
	void *ctx;
	struct lga_cam_power *power;            /* the supplies, and the waiting */
};

struct lga_cam_state {
	uint32_t supplies;                      /* bit n: this camera is a user of enum lga_cam_rail n */
	uint32_t acts;                          /* bit n: enum lga_cam_act n is on */
};

static inline const char *
lga_cam_act(const struct lga_cam_board *b, const struct lga_cam_part *part, const struct lga_cam_step *s, bool on, bool *changed)
{
	*changed = true;
	switch (s->act) {
	case LGA_CAM_SUPPLY:            return lga_cam_rail(b->power, (enum lga_cam_rail)s->arg, on, changed);
	case LGA_CAM_CLOCK:             return b->clock(b->ctx, part, on);
	case LGA_CAM_LINK_FRONT:        return b->link_front(b->ctx, on);
	case LGA_CAM_LENS_RESET:        return b->lens_reset(b->ctx, on);
	case LGA_CAM_RESET:             return b->reset(b->ctx, part, on);
	default:                        return "no such step of a camera's power";
	}
}

static inline const char *
lga_cam_down(const struct lga_cam_board *b, const struct lga_cam_part *part, struct lga_cam_state *is)
{
	const char *first = NULL;
	for (const struct lga_cam_step *s = part->down; s->act != LGA_CAM_END; s++) {
		uint32_t *set = s->act == LGA_CAM_SUPPLY ? &is->supplies : &is->acts;
		const uint32_t bit = 1u << (s->act == LGA_CAM_SUPPLY ? s->arg : s->act);
		bool changed;
		if ((*set & bit) == 0) {
			continue;
		}
		const char *why = lga_cam_act(b, part, s, false, &changed);
		*set &= ~bit;
		first = first != NULL ? first : why;
		if (changed && s->us != 0) {
			b->power->wait_us(b->power->ctx, s->us);
		}
	}
	return first;
}

/* what went on is in *is; *is has to be all zero before */
static inline const char *
lga_cam_up(const struct lga_cam_board *b, const struct lga_cam_part *part, struct lga_cam_state *is)
{
	for (const struct lga_cam_step *s = part->up; s->act != LGA_CAM_END; s++) {
		bool changed;
		const char *why = lga_cam_act(b, part, s, true, &changed);
		if (why == NULL || s->act != LGA_CAM_SUPPLY) {  /* a supply that failed is off already; a pad may not be */
			*(s->act == LGA_CAM_SUPPLY ? &is->supplies : &is->acts) |= 1u << (s->act == LGA_CAM_SUPPLY ? s->arg : s->act);
		}
		if (why == NULL && changed && s->us != 0) {
			b->power->wait_us(b->power->ctx, s->us);
		}
		if (why == NULL && s->act == LGA_CAM_SUPPLY && lga_cam_rail_is_ldo((enum lga_cam_rail)s->arg)) {
			why = slg_ldo_good(&b->power->slg, 1 + s->arg - LGA_CAM_LDO1);
		}
		if (why != NULL) {
			(void)lga_cam_down(b, part, is);
			return why;
		}
	}
	return NULL;
}

/* one register of a sensor: its address in two bytes, the value in one or two, the high byte first */
static inline const char *
lga_cam_rd(const struct lga_cam_board *b, const struct lga_cam_part *part, uint16_t reg, uint16_t *value)
{
	const uint8_t tx[2] = { (uint8_t)(reg >> 8), (uint8_t)reg };
	uint8_t rx[2] = { 0, 0 };
	const char *why = b->message(b->ctx, part->bus, part->addr, tx, 2, rx, part->data_bytes);
	if (why == NULL) {
		*value = part->data_bytes == 2 ? (uint16_t)(rx[0] << 8 | rx[1]) : rx[0];
	}
	return why;
}

static inline const char *
lga_cam_wr(const struct lga_cam_board *b, const struct lga_cam_part *part, uint16_t reg, uint16_t value)
{
	uint8_t tx[4] = { (uint8_t)(reg >> 8), (uint8_t)reg, (uint8_t)(value >> 8), (uint8_t)value };
	if (part->data_bytes == 1) {
		tx[2] = (uint8_t)value;
	}
	return b->message(b->ctx, part->bus, part->addr, tx, 2u + part->data_bytes, NULL, 0);
}

/* NULL when the sensor gives the number it should; *id is what it gave, 0 if it gave none */
static inline const char *
lga_cam_ask(const struct lga_cam_board *b, const struct lga_cam_part *part, uint16_t *id)
{
	uint16_t v = 0, low = 0;
	const char *why = NULL;
	*id = 0;
	if (part->first_words_us != 0) {
		why = lga_cam_wr(b, part, 0xfcfc, 0x4000);
		if (why == NULL) {
			why = lga_cam_wr(b, part, 0x6010, 0x0001);
		}
		b->power->wait_us(b->power->ctx, part->first_words_us);
	}
	if (why == NULL) {
		why = lga_cam_rd(b, part, part->id_reg, &v);
	}
	if (why == NULL && part->data_bytes == 1) {
		why = lga_cam_rd(b, part, part->id_reg + 1, &low);
		v = (uint16_t)(v << 8 | low);
	}
	if (why != NULL) {
		return why;
	}
	*id = v;
	return v == part->id ? NULL : "the sensor's number is not the one expected";
}

#endif /* _HAKIOS_LGA_CAM_SEQ_H_ */
