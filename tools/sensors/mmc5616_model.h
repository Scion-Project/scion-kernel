/* SPDX-License-Identifier: MIT-0 */
/* MEMSIC's MMC5616WA as its data sheet describes it: the field is set in microtesla */
#ifndef HAKIOS_TEST_MMC5616_H
#define HAKIOS_TEST_MMC5616_H

#include "wire.h"

struct mmc_model {
	struct wire_chip chip;
	const uint64_t *now_us;
	double ut[3], taken[3];         /* the field now, and as it was when the measurement was asked for */
	bool frozen;                    /* a dead chip: its registers stay as they are */
	uint8_t out[9];
	uint64_t done_at, busy_until;
	bool measuring;
	unsigned measured, other_writes, set, unset_measures;
};

static inline void
mmc_finish(struct mmc_model *m)
{
	if (!m->measuring || *m->now_us < m->done_at || m->frozen) {
		return;
	}
	m->measuring = false;
	m->measured++;
	for (int i = 0; i < 3; i++) {
		/* 20 bits, the middle is no field, 16384 counts a gauss, a gauss is 100 uT; the last bit is noise */
		const uint32_t raw = ((uint32_t)(524288 + m->taken[i] * 163.84 + 0.5) & ~1u) | (m->measured & 1);
		m->out[2 * i] = (uint8_t)(raw >> 12);
		m->out[2 * i + 1] = (uint8_t)(raw >> 4);
		m->out[6 + i] = (uint8_t)(raw << 4 | 0x5);      /* the low half is reserved */
	}
}

static inline uint8_t
mmc_read(struct wire_chip *c, uint8_t reg, unsigned index)
{
	struct mmc_model *m = c->ctx;
	const uint8_t at = (uint8_t)(reg + index);
	mmc_finish(m);
	return at < 9 ? m->out[at] : at == 0x39 ? 0x11 : 0;
}

static inline void
mmc_write(struct wire_chip *c, uint8_t reg, unsigned index, uint8_t value)
{
	struct mmc_model *m = c->ctx;
	mmc_finish(m);
	if (reg + index != 0x1b) {
		m->other_writes++;
	} else if (*m->now_us < m->busy_until) {
		;                                               /* its set pulse is not over */
	} else if (value & 0x08) {
		m->set++;
		m->busy_until = *m->now_us + 900;
	} else if (value & 0x01) {
		m->unset_measures += !(value & 0x20);
		m->measuring = true;
		memcpy(m->taken, m->ut, sizeof(m->taken));
		m->done_at = *m->now_us + 6600;
	}
}

static inline void
mmc_model_init(struct mmc_model *m, const uint64_t *now_us)
{
	memset(m, 0, sizeof(*m));
	m->chip = (struct wire_chip){ .address = 0x30, .read = mmc_read, .write = mmc_write, .ctx = m };
	m->now_us = now_us;
}

#endif /* HAKIOS_TEST_MMC5616_H */
