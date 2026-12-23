/* SPDX-License-Identifier: MIT-0 */
/*
 * ams's TMD3743 as the description of the phone's own use of it has it (docs/pixel10-sensors.md). The light is set as each channel's count
 * for a microsecond at a gain of 128, what comes back of the infrared light as a count.
 */
#ifndef HAKIOS_TEST_TMD3743_H
#define HAKIOS_TEST_TMD3743_H

#include "wire.h"

struct tmd_model {
	struct wire_chip chip;
	const uint64_t *now_us;
	double light[5];                /* clear, red, green, blue, wide */
	unsigned back;
	int8_t light_fix[5], prox_fix;  /* the same order; as the chip's registers have them */
	bool display;                   /* the display's pulses arrive */
	bool dead;
	uint8_t reg[256], light_out[15], prox_out[8], status;
	uint64_t since;
	unsigned lights, proxes, at_once;
};

static inline void
tmd_measure(struct tmd_model *m)
{
	static const uint8_t diodes[5] = { 0x8d, 0x34, 0xda, 0xb6, 0x0d };
	const uint8_t on = m->reg[0x80], trigger = m->reg[0x87];
	const bool light = (on & 3) == 3 && m->reg[0xad] == 0x70, prox = (on & 5) == 5 && m->reg[0xad] == 0x30;
	const uint64_t took = *m->now_us - m->since;
	const bool goes = !m->dead && (trigger == 0 || (trigger == 0x55 && m->reg[0xbe] == 0x40 && m->display));
	/* in step with the display it waits for the next picture, at most 16.7 ms, and its delay after that */
	const unsigned at = light ? 0x49 : 0x4c;
	const double wait = trigger == 0 ? 0 : 16667 + (m->reg[at] | m->reg[at + 1] << 8 | m->reg[at + 2] << 16) * 1.388889;

	if ((on & 7) == 7) {
		m->at_once++;
		return;
	}
	if (!goes) {
		return;
	}
	if (light) {
		const double sample_us = ((m->reg[0x83] | m->reg[0x84] << 8) + 1) * 1.388889;
		const double samples = (m->reg[0x9d] | m->reg[0x9e] << 8) + 1, full = samples * (535 * sample_us + 372);
		const uint8_t gain[5] = { m->reg[0xd0] & 7, m->reg[0xd0] >> 4, m->reg[0xd1] & 7, m->reg[0xd1] >> 4, m->reg[0xd2] & 7 };
		if (took < wait + samples * sample_us) {
			return;
		}
		for (int i = 0; i < 5; i++) {
			const int from = memcmp(m->reg + 0xd3, diodes, 5) == 0 ? i : 4 - i;
			double count = m->light[from] * samples * sample_us * (1 << gain[i]) / 128;
			count *= 1 - 0.02 * (m->light_fix[i] >> 2);
			const uint32_t v = (uint32_t)(count > full ? full + 1 : count);
			m->light_out[3 * i] = (uint8_t)v;
			m->light_out[3 * i + 1] = (uint8_t)(v >> 8);
			m->light_out[3 * i + 2] = (uint8_t)(v >> 16);
		}
		m->status |= 0x08;
		m->lights++;
		m->since = *m->now_us;
	} else if (prox && took >= wait + 2000) {
		const bool set = m->reg[0xd2] >> 4 == 7 && m->reg[0x60] == 0 && m->reg[0x6e] == 1 && m->reg[0x76] == 0x17 && m->reg[0xb4] >> 5 == 3;
		const unsigned v = set ? (unsigned)(m->back * (1 - 0.01 * (m->prox_fix >> 1))) : 0;
		m->prox_out[0] = (uint8_t)v;
		m->prox_out[1] = (uint8_t)(v >> 8);
		m->prox_out[2] = 0x44;                  /* the infrared light around */
		m->status |= 0x10;
		m->proxes++;
		m->since = *m->now_us;
	}
}

static inline uint8_t
tmd_read(struct wire_chip *c, uint8_t reg, unsigned index)
{
	struct tmd_model *m = c->ctx;
	tmd_measure(m);
	if (reg == 0xfd) {                      /* the two bursts are places of their own, not registers one after the other */
		return index < 15 ? m->light_out[index] : 0;
	}
	if (reg == 0xfb) {
		return index < 8 ? m->prox_out[index] : 0;
	}
	const uint8_t at = (uint8_t)(reg + index);
	if (at >= 2 && at <= 6) {
		return (uint8_t)m->light_fix[6 - at];
	}
	return at == 0x92 ? 0x95 : at == 0x07 ? (uint8_t)m->prox_fix : at == 0xe6 ? m->status : m->reg[at];
}

static inline void
tmd_write(struct wire_chip *c, uint8_t reg, unsigned index, uint8_t value)
{
	struct tmd_model *m = c->ctx;
	const uint8_t at = (uint8_t)(reg + index);
	tmd_measure(m);
	if (at == 0xe6) {
		m->status &= (uint8_t)~value;
		return;
	}
	m->reg[at] = value;
	if (at == 0x80) {
		m->since = *m->now_us;
		m->status = 0;
	}
}

static inline void
tmd_model_init(struct tmd_model *m, const uint64_t *now_us)
{
	memset(m, 0, sizeof(*m));
	m->chip = (struct wire_chip){ .address = 0x39, .read = tmd_read, .write = tmd_write, .ctx = m };
	m->now_us = now_us;
	m->reg[0xb4] = 0x0b;                    /* the factory's trim */
	m->reg[0xac] = 0x3f;
	m->back = 1813;                         /* what the display itself sends back */
}

#endif /* HAKIOS_TEST_TMD3743_H */
