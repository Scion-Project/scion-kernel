/* SPDX-License-Identifier: MIT-0 */
/*
 * Goermicro's SPL07-003 as its data sheet describes it. Its two readings are set as the fractions the data sheet's formula
 * takes (reading over scale factor); spl_pascal() is that formula, in floating point.
 */
#ifndef HAKIOS_TEST_SPL07_H
#define HAKIOS_TEST_SPL07_H

#include "wire.h"

struct spl_coef { int c0, c1, c00, c10, c01, c11, c20, c21, c30, c31, c40; };

struct spl_model {
	struct wire_chip chip;
	const uint64_t *now_us;
	double p, t;
	struct spl_coef coef;
	uint8_t reg[256];
	uint64_t power_at, since;
	uint8_t taken;                  /* of this round's results: 0x10 pressure, 0x20 temperature */
	uint64_t round;
	bool never_ready;
};

static inline double
spl_pascal(const struct spl_coef *c, double p, double t)
{
	return c->c00 + p * (c->c10 + p * (c->c20 + p * (c->c30 + p * c->c40))) + t * (c->c01 + p * (c->c11 + p * (c->c21 + p * c->c31)));
}

static inline double
spl_scale(uint8_t setting)
{
	static const double k[16] = { 524288, 1572864, 3670016, 7864320, 253952, 516096, 1040384, 2088960 };
	return k[setting & 0xf];
}

static inline void
spl_put(uint8_t *b, int32_t v)
{
	b[0] = (uint8_t)(v >> 16);
	b[1] = (uint8_t)(v >> 8);
	b[2] = (uint8_t)v;
}

/* the coefficients into their places */
static inline void
spl_model_coef(struct spl_model *m, struct spl_coef c)
{
	uint8_t *b = m->reg + 0x10;
	m->coef = c;
	b[0] = (uint8_t)(c.c0 >> 4);
	b[1] = (uint8_t)((unsigned)c.c0 << 4 | (c.c1 >> 8 & 0xf));
	b[2] = (uint8_t)c.c1;
	b[3] = (uint8_t)(c.c00 >> 12);
	b[4] = (uint8_t)(c.c00 >> 4);
	b[5] = (uint8_t)((unsigned)c.c00 << 4 | (c.c10 >> 16 & 0xf));
	b[6] = (uint8_t)(c.c10 >> 8);
	b[7] = (uint8_t)c.c10;
	const int pairs[5] = { c.c01, c.c11, c.c20, c.c21, c.c30 };
	for (int i = 0; i < 5; i++) {
		b[8 + 2 * i] = (uint8_t)(pairs[i] >> 8);
		b[9 + 2 * i] = (uint8_t)pairs[i];
	}
	b[18] = (uint8_t)(c.c31 >> 4);
	b[19] = (uint8_t)((unsigned)c.c31 << 4 | (c.c40 >> 8 & 0xf));
	b[20] = (uint8_t)c.c40;
}

static inline uint8_t
spl_read(struct wire_chip *c, uint8_t reg, unsigned index)
{
	struct spl_model *m = c->ctx;
	const uint8_t at = (uint8_t)(reg + index);
	const uint64_t now = *m->now_us;
	const bool runs = (m->reg[8] & 7) == 7;
	/* four rounds a second in the setting this kernel uses: the first pressure after the first temperature */
	const uint64_t round = runs ? (now - m->since) / 250000 : 0;
	if (runs && round != m->round) {
		m->round = round;
		m->taken = 0;
	}
	const bool new_p = runs && round > 0, new_t = runs && (round > 0 || now - m->since > 4000);
	if (at == 8) {
		const bool ready = now - m->power_at > 12000 && !m->never_ready, coef = now - m->power_at > 40000 && !m->never_ready;
		return (uint8_t)(m->reg[8] | (coef ? 0x80 : 0) | (ready ? 0x40 : 0) | (new_t && !(m->taken & 0x20) ? 0x20 : 0) |
		    (new_p && !(m->taken & 0x10) ? 0x10 : 0));
	}
	if (at < 6) {
		uint8_t b[6] = { 0x80, 0, 0, 0x80, 0, 0 };      /* nothing measured yet */
		if (new_p) {
			spl_put(b, (int32_t)(m->p * spl_scale(m->reg[6])));
		}
		if (new_t) {
			spl_put(b + 3, (int32_t)(m->t * spl_scale(m->reg[7])));
		}
		m->taken |= at < 3 ? 0x10 : 0x20;
		return b[at];
	}
	if (at >= 0x10 && at < 0x25 && now - m->power_at <= 40000) {
		return 0;
	}
	return at == 0x0d ? 0x11 : m->reg[at];
}

static inline void
spl_write(struct wire_chip *c, uint8_t reg, unsigned index, uint8_t value)
{
	struct spl_model *m = c->ctx;
	const uint8_t at = (uint8_t)(reg + index);
	if (at == 8) {
		value &= 7;
		m->since = *m->now_us;
		m->round = 0;
		m->taken = 0;
	}
	m->reg[at] = value;
}

static inline void
spl_model_init(struct spl_model *m, const uint64_t *now_us)
{
	memset(m, 0, sizeof(*m));
	m->chip = (struct wire_chip){ .address = 0x77, .read = spl_read, .write = spl_write, .ctx = m };
	m->now_us = now_us;
	m->power_at = *now_us;
	spl_model_coef(m, (struct spl_coef){ .c0 = 204, .c1 = -261, .c00 = 81000, .c10 = -52000, .c01 = -2800, .c11 = 1300,
		.c20 = -11000, .c21 = 180, .c30 = -1500, .c31 = -40, .c40 = 60 });
	m->p = -0.35;
	m->t = 0.32;
}

#endif /* HAKIOS_TEST_SPL07_H */
