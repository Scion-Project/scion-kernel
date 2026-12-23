/* SPDX-License-Identifier: MIT-0 */
/*
 * TDK's ICM-45631 as its family's register headers and the phone's own start of it describe it: what the chip feels is set in
 * g and degrees a second, what comes out is what its registers say with the ranges it was given. It starts as some earlier kernel
 * left it, not as after power on.
 */
#ifndef HAKIOS_TEST_ICM45631_H
#define HAKIOS_TEST_ICM45631_H

#include "wire.h"

struct icm_model {
	struct wire_chip chip;
	const uint64_t *now_us;
	double g[3], dps[3];
	uint8_t reg[256], behind[0x10000];
	uint64_t reset_until, accel_since, gyro_since;
	unsigned resets, unready_writes;
};

static inline int16_t
icm_clip(double v)
{
	return (int16_t)(v > 32767 ? 32767 : v < -32767 ? -32767 : v < 0 ? v - 0.5 : v + 0.5);
}

static inline uint8_t
icm_read(struct wire_chip *c, uint8_t reg, unsigned index)
{
	struct icm_model *m = c->ctx;
	const uint8_t at = (uint8_t)(reg + index);
	const uint64_t now = *m->now_us;
	if (now < m->reset_until) {
		return at == 0x7f ? 0x02 : 0;
	}
	if (at < 12) {
		static const double accel_range[8] = { 0, 16, 8, 4, 2 }, gyro_range[16] = { 0, 2000, 1000, 500, 250 };
		const unsigned axis = at / 2;
		const bool gyro = axis >= 3;
		const bool on = gyro ? (m->reg[0x10] & 0x0c) == 0x0c : (m->reg[0x10] & 0x03) == 0x03;
		int16_t v = INT16_MIN;
		if (on && !gyro && now - m->accel_since >= 10000) {
			v = icm_clip(m->g[axis] * 32768 / accel_range[m->reg[0x1b] >> 4 & 7]);
		} else if (on && gyro && now - m->gyro_since >= 45000) {
			/* it swings until 70 ms after it was switched on */
			v = icm_clip((m->dps[axis - 3] + (now - m->gyro_since < 70000 ? 300 : 0)) * 32768 / gyro_range[m->reg[0x1c] >> 4]);
		}
		return (uint8_t)((uint16_t)v >> (at & 1 ? 8 : 0));
	}
	if (at == 0x7e) {
		return m->behind[m->reg[0x7c] << 8 | m->reg[0x7d]];
	}
	return m->reg[at];
}

static inline void
icm_write(struct wire_chip *c, uint8_t reg, unsigned index, uint8_t value)
{
	struct icm_model *m = c->ctx;
	const uint8_t at = (uint8_t)(reg + index);
	if (*m->now_us < m->reset_until) {
		m->unready_writes++;
		return;
	}
	if (at == 0x7f && (value & 0x02)) {
		memset(m->reg, 0, sizeof(m->reg));
		memset(m->behind, 0x44, sizeof(m->behind));     /* some value: only named bits may be touched */
		m->reg[0x72] = 0xe8;
		m->reset_until = *m->now_us + 1500;
		m->resets++;
		return;
	}
	if (at == 0x10) {
		if ((value & 0x03) == 0x03 && (m->reg[0x10] & 0x03) != 0x03) {
			m->accel_since = *m->now_us;
		}
		if ((value & 0x0c) == 0x0c && (m->reg[0x10] & 0x0c) != 0x0c) {
			m->gyro_since = *m->now_us;
		}
	}
	if (at == 0x7e) {
		m->behind[m->reg[0x7c] << 8 | m->reg[0x7d]] = value;
	}
	m->reg[at] = value;
}

static inline void
icm_model_init(struct icm_model *m, const uint64_t *now_us)
{
	memset(m, 0, sizeof(*m));
	m->chip = (struct wire_chip){ .address = 0x68, .read = icm_read, .write = icm_write, .ctx = m };
	m->now_us = now_us;
	memset(m->reg, 0x15, sizeof(m->reg));
	memset(m->behind, 0xff, sizeof(m->behind));
	m->reg[0x72] = 0xe8;
	m->reg[0x7f] = 0;
	m->g[2] = 1;
}

#endif /* HAKIOS_TEST_ICM45631_H */
