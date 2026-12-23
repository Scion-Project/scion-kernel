/* SPDX-License-Identifier: MIT-0 */
/*
 * The model behind tools/lga_cam_raw_test.c: the Pixel 10's camera front end (resets, PHYs, hosts, one stream with its
 * writer, the picture generator, the SMMU) and its sensors' registers, and a bench with the driver's structures on it.
 */
#ifndef LGA_CAM_RAW_MODEL_H
#define LGA_CAM_RAW_MODEL_H

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.lga_cam_search.h"
#include "hakios.lga_cam_shoot.h"
#include "hakios.lga_fe_smmu.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
IS(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

#define WORDS           (LGA_FE_SIZE / 4)
#define SLOTS           3
#define PLACE(i)        (0x880000000ULL + (i) * 0x2000000ULL)
#define RECORD(i)       (0x890000000ULL + (i) * 64)
#define LINKS           0x800000u
#define S0              0xa49000u
#define PHY_LOG         1200

struct model {
	uint32_t *reg;                          /* the window */
	uint64_t us, frame_at;                  /* the time; the next frame's start */
	uint32_t period, active;                /* of a frame, and of its lines */
	bool in_frame, stored;
	/* what the writer took at the frame's start */
	uint64_t address, record, number;
	uint32_t stride, crop, crop_size, crop_at;
	uint64_t frames, late;
	uint32_t resets;
	/* how it fails */
	bool stuck_unit, stuck_csis, dead_phy, stuck_writer, stuck_abort, smmu_stuck;
	uint64_t skip;                          /* the writer leaves this frame out (its number); 0 none */
	uint32_t open_smmu;
	/* memory */
	uint16_t *place[SLOTS];
	uint32_t place_words;
	uint8_t records[SLOTS][64];
	unsigned bad;
	/* the PHYs' writes since the control's first */
	struct { uint32_t at, value; } phy[PHY_LOG];
	unsigned phys;
	/* the sensor */
	const struct lga_cam_part *part;
	uint16_t pub[0x10000], priv[0x10000];   /* as written: pages 0x4000 and others; the Sony's bytes in pub */
	uint16_t page;
	unsigned messages, fail_message;        /* the nth fails ... */
	uint16_t failed_reg;                    /* ... which was to this */
	bool streams, held;
	uint64_t stream_at;
	unsigned held_writes, order_bad;
};

static uint32_t *
R(struct model *m, uint32_t at)
{
	return &m->reg[at / 4];
}

/* a link's way from the sensor to the receiver is as the notes want it */
static bool
link_runs(struct model *m, unsigned link, bool cphy)
{
	const uint32_t host = LINKS + (link == 1 ? 0x3d000 : link == 4 ? 0xbc000 : 0xfc000);
	const uint32_t first = LINKS + (link == 1 ? 0x38000 : link == 4 ? 0x98000 : 0xd8000);
	bool ok = *R(m, host + 0x00c) == 1 && *R(m, host + 0x010) == 3 && *R(m, host + 0x100) == cphy && *R(m, host + 0x104) == 8 &&
	    *R(m, host + 0x800) == 0x002b002b && *R(m, host + 0x818) == (cphy ? 0x101u : 0x10101u) && *R(m, first) == (cphy ? 0x2a703u : 0xa703u);
	if (!cphy) {
		ok = ok && *R(m, first + 0x20000) == 0xa603 && *R(m, host + 0x400) == 1 && *R(m, host + 0x404) == 0x100000;
	}
	return ok;
}

static unsigned
sensor_word(const struct model *m, uint16_t reg)
{
	return m->part->data_bytes == 2 ? m->pub[reg] : (unsigned)(m->pub[reg] << 8 | m->pub[reg + 1]);
}

static bool
source_runs(struct model *m)
{
	const uint32_t source = *R(m, S0 + 0x16c);
	const uint32_t size = *R(m, S0 + 0x154);
	if (*R(m, 0xa4707c) != 1 || *R(m, S0 + 0x040) != 1 || *R(m, S0 + 0x170) != 0x2b00 || (source >> 8 & 15) != 2 || *R(m, 0xc41010) != 1 ||
	    *R(m, 0xc41000) != 0x46 || (*R(m, 0xc41004) & 0x11) != 0x11) {
		return false;
	}
	if (source & 0x10) {
		return *R(m, 0xa47084) == 1 && *R(m, 0xa70000) == size && (*R(m, 0xa7001c) & 0xf) == 0;
	}
	if (m->part == NULL || !m->streams) {
		return false;
	}
	const unsigned cam = m->part->bus == 1 ? 0 : m->part->bus == 13 ? 1 : m->part->bus == 3 ? 2 : 3;
	const unsigned link = cam == 0 ? 1 : cam == 1 ? 4 : 6;
	return source >> 24 == link && link_runs(m, link, cam == 0) && (cam == 0 || size == (sensor_word(m, 0x034c) | sensor_word(m, 0x034e) << 16));
}

static int
slot_of(const struct model *m, uint64_t pa, bool record)
{
	for (int i = 0; i < SLOTS; i++) {
		if (pa == (record ? RECORD(i) : PLACE(i))) {
			return i;
		}
	}
	(void)m;
	return -1;
}

/* a sample as the source sends it, by the place in the whole picture */
static uint16_t
sample(struct model *m, uint32_t x, uint32_t y)
{
	if (*R(m, S0 + 0x16c) & 0x10) {
		const uint32_t two = *R(m, (y & 1) ? 0xa70010 : 0xa7000c);
		return (uint16_t)((x & 1 ? two >> 16 : two & 0xffff) >> 4);
	}
	return (uint16_t)((x + 3 * y) & 0x3ff);
}

static void
store(struct model *m)
{
	const int slot = slot_of(m, m->address, false), record = slot_of(m, m->record, true);
	const uint32_t size = *R(m, S0 + 0x154);
	uint32_t w = size & 0xffff, h = size >> 16, x0 = 0, y0 = 0;
	if (m->crop) {
		w = m->crop_size & 0xffff;
		h = m->crop_size >> 16;
		x0 = m->crop_at & 0xffff;
		y0 = m->crop_at >> 16;
	}
	if (slot < 0 || record != slot || (uint64_t)m->stride * h / 2 > m->place_words) {
		m->bad++;
		return;
	}
	/* (the corners of a camera's picture are enough, all of a generated one is checked) */
	for (uint32_t y = 0; y < h; y++) {
		for (uint32_t x = 0; x < w; x += (*R(m, S0 + 0x16c) & 0x10) || y < 2 || y > h - 3 ? 1 : w - 1) {
			m->place[slot][(uint64_t)y * m->stride / 2 + x] = sample(m, x0 + x, y0 + y);
		}
	}
	memcpy(m->records[record], &m->number, 8);
	memset(m->records[record] + 12, 0, 4);
}

static void
start_frame(struct model *m)
{
	m->in_frame = true;
	m->frames++;
	m->stored = *R(m, S0 + 0x044) == 1 && *R(m, S0 + 0x440) == 1 && *R(m, S0 + 0x450) == 2;
	if (m->stored) {
		m->address = *R(m, S0 + 0x4c0) | (uint64_t)*R(m, S0 + 0x4c4) << 32;
		m->record = *R(m, S0 + 0x410) | (uint64_t)*R(m, S0 + 0x414) << 32;
		m->number = *R(m, S0 + 0x408) | (uint64_t)*R(m, S0 + 0x40c) << 32;
		m->stride = *R(m, S0 + 0x454);
		m->crop = *R(m, S0 + 0x444);
		m->crop_size = *R(m, S0 + 0x448);
		m->crop_at = *R(m, S0 + 0x44c);
		*R(m, S0 + 0x044) = 0;
		*R(m, S0 + 0x854) = 1;
		if (m->skip != 0 && m->number == m->skip) {
			m->stored = false;
		}
	} else {
		m->late++;
		*R(m, S0 + 0x088) |= 1u << 4;
	}
	if (*R(m, S0 + 0x100) == 1 && (*R(m, S0 + 0x054) & 1)) {
		*R(m, S0 + 0x04c) |= 1;
	}
}

static void
end_frame(struct model *m)
{
	m->in_frame = false;
	if (!m->stuck_writer) {
		*R(m, S0 + 0x854) = 0;
	}
	if (m->stored) {
		store(m);
	}
	if (m->stored && *R(m, S0 + 0x118) == 1 && *R(m, S0 + 0x114) == 1) {
		*R(m, S0 + 0x04c) |= *R(m, S0 + 0x054) & 0x68;
	}
}

static void
wait_us(void *ctx, uint32_t us)
{
	struct model *m = ctx;
	for (; us > 0; us -= us < 100 ? us : 100) {
		m->us += us < 100 ? us : 100;
		if (m->in_frame && m->us >= m->frame_at + m->active) {
			end_frame(m);
			m->frame_at += m->period;
		} else if (!m->in_frame && source_runs(m)) {
			if (m->frame_at == 0) {
				m->frame_at = m->us + 5000;
			}
			if (m->us >= m->frame_at) {
				start_frame(m);
			}
		}
	}
}

static uint32_t
rd(void *ctx, uint32_t at)
{
	struct model *m = ctx;
	if ((at & 3) != 0 || at >= LGA_FE_SIZE) {
		m->bad++;
		return 0;
	}
	for (unsigned i = 0; i < 5; i++) {
		if (at == 0xb8003c + i * 0x10000 && !(m->stuck_unit && i == 3)) {
			*R(m, at) >>= 1;                /* two looks and it is done */
		}
	}
	if (at == 0xa4003c && *R(m, at) != 0) {
		*R(m, at) -= !m->stuck_csis;
		return 1;
	}
	if (at == 0xd00044 && !m->smmu_stuck) {
		*R(m, at) &= 0x7fffffff;
	}
	return *R(m, at);
}

static void
wr(void *ctx, uint32_t at, uint32_t v)
{
	struct model *m = ctx;
	if ((at & 3) != 0 || at >= LGA_FE_SIZE) {
		m->bad++;
		return;
	}
	if (at >= 0xd00000 && at < 0xd40000) {
		m->open_smmu++;
		if (at != 0xd00044 || (v & 0x80000000) == 0) {
			m->bad++;
		}
	}
	/* written back to clear */
	if (at == S0 + 0x04c || at == S0 + 0x088 || at == S0 + 0x004) {
		*R(m, at) &= ~v;
		return;
	}
	if (at == 0xa47080) {
		*R(m, 0xa4707c) &= ~v;
		return;
	}
	if (at == 0xa4708c && v == 1 && !m->stuck_abort) {
		*R(m, S0 + 0x854) = 0;
		*R(m, S0 + 0x004) |= 1;
		m->in_frame = false;
	}
	*R(m, at) = v;
	for (unsigned i = 0; i < 5; i++) {
		if (at == 0xb80010 + i * 0x10000 && v == 1) {
			*R(m, at + 0x2c) = *R(m, at - 8) == 7 ? 3 : 0;
			m->resets += *R(m, at - 8) == 7;
		}
	}
	if (at == 0xa40010 && v == 1 && *R(m, 0xa40008) == 0xf) {
		m->resets++;
		*R(m, 0xa4003c) = 4;
		memset(R(m, S0), 0, 0x1000);
		*R(m, 0xa4707c) = 0;
	}
	/* the PHYs */
	if (at >= LINKS && at < LINKS + 0x100000 && (at & 0x1ffff) != 0x18000 && !((at & 0x3ffff) >= 0x3c000 && (at & 0x3ffff) < 0x3e000)) {
		if (m->phys < PHY_LOG) {
			m->phy[m->phys].at = at - LINKS;
			m->phy[m->phys].value = v;
		}
		m->phys++;
	}
	if (at >= LINKS && at < LINKS + 0x100000 && (at & 0x1ffff) == 0x18000) {
		if ((v & 3) == 0) {
			*R(m, at + 8) = 0;
		} else if (v >> 20 == 7 && !m->dead_phy) {
			*R(m, at + 8) = 1;              /* its lanes at rest, if its sensor's are */
			if (m->part != NULL && !m->streams) {
				const uint32_t p = at - LINKS;
				*R(m, at + 8) |= p == 0x98000 || p == 0xd8000 ? 0x130 : p == 0x38000 ? 0x10 : 0x30;
			}
		}
	}
}

static uint64_t
number(void *ctx, unsigned slot)
{
	uint64_t n;
	memcpy(&n, ((struct model *)ctx)->records[slot], 8);
	return n;
}

static void
wipe(void *ctx, unsigned slot)
{
	struct model *m = ctx;
	memset(m->records[slot], 0, 64);
	memset(m->records[slot], 0xff, 8);
	memset(m->records[slot] + 32, 0xff, 4);
}

static const char *
message(void *ctx, uint8_t bus, uint8_t addr, const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx)
{
	struct model *m = ctx;
	const uint16_t reg = (uint16_t)(tx[0] << 8 | tx[1]);
	(void)rx;
	if (m->part == NULL || bus != m->part->bus || addr != m->part->addr || nrx != 0) {
		m->bad++;
		return "nobody there";
	}
	if (++m->messages == m->fail_message) {
		m->failed_reg = reg;
		return "planned";
	}
	const uint16_t v = ntx == 4 ? (uint16_t)(tx[2] << 8 | tx[3]) : tx[2];
	const bool sony = m->part->data_bytes == 1;
	if (sony ? ntx != 3 && ntx != 4 : ntx != 4) {
		m->bad++;
	}
	if (sony) {
		m->pub[reg] = tx[2];
		if (ntx == 4) {
			m->pub[reg + 1] = tx[3];
		}
	} else if (reg == 0xfcfc) {
		m->page = v;
	} else {
		(m->page == 0x4000 ? m->pub : m->priv)[reg] = v;
	}
	if (!sony && m->page != 0x4000) {
		return NULL;
	}
	if (reg == 0x0104) {
		m->held = sony ? v == 1 : v == 0x0101;
	}
	if ((reg == 0x0202 || reg == 0x0204 || reg == 0x020e) && m->held) {
		m->held_writes++;
	}
	if (reg == 0x0100) {
		const bool on = sony ? v == 1 : v >> 8 == 1;
		if (on && (*R(m, 0xa4707c) != 1 || *R(m, S0 + 0x044) != 1)) {
			m->order_bad++;                 /* it may stream only into a receiver that waits */
		}
		if (on) {
			m->frame_at = m->us + 5000;
		}
		m->streams = on;
	}
	return NULL;
}

struct bench {
	struct model m;
	struct lga_fe fe;
	struct lga_fe_ring ring;
	struct lga_cam_power power;
	struct lga_cam_board board;
};

static void
end(struct bench *t)
{
	free(t->m.reg);
	for (unsigned i = 0; i < SLOTS; i++) {
		free(t->m.place[i]);
	}
}

static void
make(struct bench *t, unsigned cam, uint32_t period)
{
	memset(t, 0, sizeof(*t));
	struct model *m = &t->m;
	m->reg = calloc(WORDS, 4);
	m->period = period;
	m->active = period - 1500;
	m->part = lga_cam_part(cam);
	m->place_words = 8416 * 3120 / 2;
	for (unsigned i = 0; i < SLOTS; i++) {
		m->place[i] = calloc(m->place_words, 2);
	}
	for (unsigned i = 0; i < 8; i++) {      /* what a boot loader may have left */
		*R(m, LINKS + 0x18000 + i * 0x20000) = 0x703;
	}
	*R(m, 0xc41004) = 0x101;
	t->fe = (struct lga_fe){ .rd = rd, .wr = wr, .wait_us = wait_us, .ctx = m };
	t->ring = (struct lga_fe_ring){ .fe = &t->fe, .slots = SLOTS, .number = number, .wipe = wipe, .ctx = m };
	for (unsigned i = 0; i < SLOTS; i++) {
		t->ring.address[i] = PLACE(i);
		t->ring.record[i] = RECORD(i);
	}
	t->power = (struct lga_cam_power){ .wait_us = wait_us, .ctx = m };
	t->board = (struct lga_cam_board){ .message = message, .ctx = m, .power = &t->power };
}

#endif /* LGA_CAM_RAW_MODEL_H */
