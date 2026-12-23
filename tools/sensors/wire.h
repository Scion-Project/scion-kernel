/* SPDX-License-Identifier: MIT-0 */
/*
 * Two wires with chips on them, for the tests of what moves them: the software I2C master, the sensor chips' files and the Pixel 10's
 * sensor driver. A chip here sees nothing but the two levels, as a real one does: it finds the start, the bits and the stop
 * itself, answers by holding the data wire down, and notes everything the master does that fast mode (400 kHz) forbids.
 * Written from NXP's UM10204.
 */
#ifndef HAKIOS_TEST_WIRE_H
#define HAKIOS_TEST_WIRE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct wire_chip {
	uint8_t address;
	/* the index-th byte of a burst that began at `reg` */
	uint8_t (*read)(struct wire_chip *c, uint8_t reg, unsigned index);
	void (*write)(struct wire_chip *c, uint8_t reg, unsigned index, uint8_t value);
	void *ctx;
	bool gone;                      /* no power: it holds nothing and answers nothing */
	unsigned refuse_byte;           /* this data byte (from 1) of a write is not taken */
	unsigned stretch_us;            /* holds the clock this long after each byte */
	/* its own */
	enum { IDLE, ADDRESS, WRITE, READ, DEAF } state;
	unsigned bits, index;
	uint8_t shift, reg, out;
	bool holds_data, more;
	uint64_t clock_held_until;
	unsigned messages;
};

struct wire {
	struct wire_chip *chip[8];
	unsigned chips;
	bool clock, data;               /* the master's: true is let go */
	bool clock_was, data_was;       /* the levels as they were last */
	bool no_pull_clock, no_pull_data;
	uint64_t now_us, clock_at, data_at, start_at, stop_at;
	unsigned starts, stops, repeated;
	bool busy, stopped_once;
	const char *broken;             /* the first rule the master broke */
};

static inline void
wire_rule(struct wire *w, bool kept, const char *rule)
{
	if (!kept && w->broken == NULL) {
		w->broken = rule;
	}
}

static inline bool
wire_clock(const struct wire *w)
{
	bool up = w->clock && !w->no_pull_clock;
	for (unsigned i = 0; i < w->chips; i++) {
		up = up && (w->chip[i]->gone || w->now_us >= w->chip[i]->clock_held_until);
	}
	return up;
}

static inline bool
wire_data(const struct wire *w)
{
	bool up = w->data && !w->no_pull_data;
	for (unsigned i = 0; i < w->chips; i++) {
		up = up && (w->chip[i]->gone || !w->chip[i]->holds_data);
	}
	return up;
}

static inline void
chip_next_byte(struct wire_chip *c)
{
	c->out = c->read(c, c->reg, c->index++);
	c->holds_data = !(c->out >> 7 & 1);
}

/* the clock fell: what this chip puts on the data wire for the next bit */
static inline void
chip_clock_fell(struct wire *w, struct wire_chip *c)
{
	if (c->state == IDLE || c->state == DEAF) {
		return;
	}
	if (c->bits == 8) {             /* the ninth bit is next */
		if (c->state == READ) {
			c->holds_data = false;
			return;
		}
		bool take = true;
		if (c->state == ADDRESS) {
			take = c->shift >> 1 == c->address;
		} else if (c->index == 0) {
			c->reg = c->shift;
			c->index = 1;
		} else if (c->refuse_byte != 0 && c->index == c->refuse_byte) {
			take = false;
		} else {
			c->write(c, c->reg, c->index++ - 1, c->shift);
		}
		c->holds_data = take;
		if (!take) {
			c->state = DEAF;
		}
		if (c->stretch_us) {
			c->clock_held_until = w->now_us + c->stretch_us;
		}
	} else if (c->bits == 9) {      /* that was the ninth: a new byte */
		c->bits = 0;
		c->holds_data = false;
		if (c->state == ADDRESS) {
			c->messages++;
			c->state = c->shift & 1 ? READ : WRITE;
			c->index = 0;
			c->more = true;
		}
		if (c->state == READ) {
			if (c->more) {
				chip_next_byte(c);
			} else {
				c->state = DEAF;
			}
		}
	} else if (c->state == READ) {
		c->holds_data = !(c->out >> (7 - c->bits) & 1);
	}
}

static inline void
chip_clock_rose(struct wire_chip *c, bool data)
{
	if (c->state == IDLE || c->state == DEAF) {
		return;
	}
	if (c->bits < 8) {
		c->shift = (uint8_t)(c->shift << 1 | data);
	} else if (c->state == READ) {
		c->more = !data;
	}
	c->bits++;
}

/* the levels may have changed */
static inline void
wire_look(struct wire *w)
{
	const bool clock = wire_clock(w), data = wire_data(w);
	if (clock && w->clock_was && data != w->data_was) {
		if (!data) {
			wire_rule(w, !w->stopped_once || w->now_us - w->stop_at >= 2, "1.3 us between a stop and a start");
			wire_rule(w, w->now_us - w->clock_at >= 1, "0.6 us of clock before a start");
			w->starts++;
			w->repeated += w->busy;
			w->busy = true;
			w->start_at = w->now_us;
			for (unsigned i = 0; i < w->chips; i++) {
				struct wire_chip *c = w->chip[i];
				c->state = c->gone ? IDLE : ADDRESS;
				c->bits = 0;
				c->holds_data = false;
			}
		} else {
			wire_rule(w, w->now_us - w->clock_at >= 1, "0.6 us of clock before a stop");
			w->stops++;
			w->busy = false;
			w->stopped_once = true;
			w->stop_at = w->now_us;
			for (unsigned i = 0; i < w->chips; i++) {
				w->chip[i]->state = IDLE;
				w->chip[i]->holds_data = false;
			}
		}
		w->data_at = w->now_us;
	} else if (clock != w->clock_was) {
		if (clock) {
			wire_rule(w, !w->busy || w->now_us - w->clock_at >= 2, "the clock low for 1.3 us");
			wire_rule(w, !w->busy || w->now_us - w->data_at >= 1, "the data there before the clock rises");
		} else {
			wire_rule(w, w->now_us - w->clock_at >= 1, "the clock high for 0.6 us");
			wire_rule(w, w->starts == 0 || w->now_us - w->start_at >= 1, "0.6 us after a start");
		}
		w->clock_at = w->now_us;
		for (unsigned i = 0; i < w->chips; i++) {
			if (w->chip[i]->gone) {
				continue;
			}
			if (clock) {
				chip_clock_rose(w->chip[i], data);
			} else {
				chip_clock_fell(w, w->chip[i]);
			}
		}
	} else if (data != w->data_was) {
		w->data_at = w->now_us;
	}
	w->clock_was = clock;
	w->data_was = wire_data(w);
}

static inline void
wire_set(struct wire *w, bool is_clock, bool high)
{
	if (is_clock) {
		w->clock = high;
	} else {
		w->data = high;
	}
	wire_look(w);
}

static inline bool
wire_get(struct wire *w, bool is_clock)
{
	return is_clock ? wire_clock(w) : wire_data(w);
}

static inline void
wire_wait(struct wire *w, uint32_t us)
{
	while (us-- > 0) {
		w->now_us++;
		wire_look(w);
	}
}

static inline void
wire_init(struct wire *w)
{
	*w = (struct wire){ .clock = true, .data = true, .clock_was = true, .data_was = true, .now_us = 100 };
}

static inline void
wire_add(struct wire *w, struct wire_chip *c)
{
	w->chip[w->chips++] = c;
}

#endif /* HAKIOS_TEST_WIRE_H */
