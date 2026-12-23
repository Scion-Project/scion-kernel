// SPDX-License-Identifier: MIT-0
/*
 * The Pixel 10's three lens chips driven on a computer (tools/lga-lens-test.sh, under the sanitizers):
 * drivers/camera/lga/lens/hakios.lga_lens.h against a model of each chip's registers, its factory memory and a lens that takes
 * its time. The model counts every message that no lens driver should send: a register the chip keeps for good, a target
 * outside the factory's travel, a command to a chip that was not ready, a message before the chip had its time.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.lga_lens.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
IS(const char *why, const char *start)
{
	return why != NULL && strncmp(why, start, strlen(start)) == 0;
}

struct model {
	uint64_t us;
	unsigned cam;
	uint32_t wait_us;                       /* the chip answers from then on */
	uint8_t ends[12];                       /* the factory's, as they lie in the memory */
	bool turned;                            /* the main chip gives a word's bytes the other way round */
	uint16_t least, most;                   /* a target outside is a fault */
	uint32_t target, is;                    /* the lens */
	bool focus, middle, asleep, stuck, dead;
	uint32_t memory_at, correct, hold;
	uint8_t low;
	unsigned busy;                          /* status reads until the chip is ready again */
	unsigned bad, messages, writes, moves, fail_message;
	bool told_middle_first;
};
static struct model m;

static void
wait_us(void *ctx, uint32_t us)
{
	(void)ctx;
	for (uint32_t t = 0; t < us; t += 1000) {
		if (m.focus && !m.stuck) {              /* a tenth of the way each millisecond */
			const int way = (int)m.target - (int)m.is;
			m.is = (uint32_t)((int)m.is + (way / 10 != 0 ? way / 10 : way > 0 ? 1 : way < 0 ? -1 : 0));
		}
	}
	m.us += us;
}

static void
sent_to(uint32_t to)
{
	m.target = to;
	m.moves++;
	m.bad += to < m.least || to > m.most;
}

static void
main_write(uint16_t reg, uint32_t v)
{
	if (reg == 0x3000) {
		m.memory_at = (v - 0x84000) * 2;
		return;
	}
	m.bad += m.busy != 0;                           /* a command while it was at the last one */
	m.busy = 2;
	switch (reg) {
	case 0xf010:
		m.told_middle_first = m.told_middle_first || (v == 3 && !m.focus);
		m.bad += (v & ~0x70007u) != 0 || (m.asleep && m.fail_message == 0);
		m.middle = (v & 3) != 0 || (m.middle && (v & 0x30000) == 0);
		m.focus = (v & 4) != 0 || (m.focus && (v & 0x40000) == 0);
		break;
	case 0xf012: m.correct = v; break;
	case 0xf01a: m.bad += v >> 16 != 2 || !m.focus; sent_to(v & 0xffff); break;
	case 0xf01c: m.hold = v; break;
	case 0xf01f: m.bad += v == 2 && (m.focus || m.middle) && m.fail_message == 0; m.asleep = v != 0; break;
	default: m.bad++;
	}
}

static const char *
message(void *ctx, uint8_t bus, uint8_t addr, const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx)
{
	static const struct { uint8_t bus, addr, regs; } at[LGA_CAMS] = { { 1, 0x24, 2 }, { 0, 0, 0 }, { 3, 0x61, 2 }, { 8, 0x0c, 1 } };
	(void)ctx;
	m.messages++;
	if (m.dead || (m.fail_message != 0 && m.messages == m.fail_message)) {
		return "planned";
	}
	m.bad += m.us < m.wait_us;
	if (m.cam == LGA_CAM_FRONT && bus == 8 && addr == 0x51) {
		const unsigned a = (unsigned)(tx[0] << 8 | tx[1]);
		m.bad += ntx != 2 || nrx == 0 || a < 0x7b4 || a + nrx > 0x7c0;
		if (m.bad == 0) {
			memcpy(rx, m.ends + (a - 0x7b4), nrx);
		}
		return NULL;
	}
	if (bus != at[m.cam].bus || addr != at[m.cam].addr || ntx < at[m.cam].regs) {
		m.bad++;
		return "nobody there";
	}
	const uint16_t reg = at[m.cam].regs == 2 ? (uint16_t)(tx[0] << 8 | tx[1]) : tx[0];
	const uint8_t *v = tx + at[m.cam].regs;
	const size_t nv = ntx - at[m.cam].regs;
	m.writes += nv != 0;
	if (m.cam == LGA_CAM_MAIN) {
		uint32_t is = 0;
		if (nv != 0) {
			m.bad += nv != 4 || nrx != 0;
			main_write(reg, (uint32_t)v[0] << 24 | (uint32_t)v[1] << 16 | (uint32_t)v[2] << 8 | v[3]);
			return NULL;
		}
		m.bad += nrx != 4;
		if (reg == 0x4000) {
			m.bad += m.memory_at < 0x7b4 || m.memory_at > 0x7bc;
			for (unsigned i = 0; m.bad == 0 && i < 4; i++) {
				rx[i] = m.ends[m.memory_at - 0x7b4 + (m.turned ? 3 - i : i)];
			}
			m.memory_at += 4;
			return NULL;
		}
		if (reg == 0xf100) {
			is = m.busy != 0;
			m.busy -= m.busy != 0;
		} else if (reg == 0x0538) {
			is = m.is;
		} else {
			m.bad++;
		}
		for (unsigned i = 0; i < 4; i++) {
			rx[i] = (uint8_t)(is >> (24 - 8 * i));
		}
		return NULL;
	}
	if (m.cam == LGA_CAM_TELE) {
		if (nv != 0) {
			m.bad += nv != 1 || (reg != 0x0200 && reg != 0x0204 && reg != 0x0205 && reg != 0x0b00) || m.busy != 0;
			if (reg == 0x0200) {
				m.focus = v[0] == 1;
			} else if (reg == 0x0204) {
				m.low = v[0];
			} else if (reg == 0x0205) {
				m.bad += !m.focus;
				sent_to((uint32_t)v[0] << 8 | m.low);
			}
		} else if (reg == 0x0201) {
			rx[0] = m.busy == 0;
			m.busy -= m.busy != 0;
		} else if (reg == 0x0208 && nrx == 2) {
			rx[0] = (uint8_t)m.is;
			rx[1] = (uint8_t)(m.is >> 8);
		} else if (reg == 0xc7b4 && nrx == 12) {
			memcpy(rx, m.ends, 12);
		} else {
			m.bad++;
		}
		return NULL;
	}
	if (nv != 0) {
		m.bad += nv != 1 || reg > 2;
		if (reg == 2) {
			m.bad += v[0] != 0 && v[0] != 0x40;
			m.focus = v[0] == 0;
			m.asleep = v[0] == 0x40;
		} else if (reg == 0) {
			m.low = v[0];
		} else {
			m.bad += (v[0] & 3) != 0;
			sent_to((uint32_t)m.low << 6 | v[0] >> 2);
		}
	} else if (reg == 0x84 && nrx == 2) {
		rx[0] = (uint8_t)(m.is >> 6);
		rx[1] = (uint8_t)(m.is << 2);
	} else {
		m.bad++;
	}
	return NULL;
}

static struct lga_cam_power power = { .wait_us = wait_us };
static const struct lga_cam_board board = { .message = message, .power = &power };

/* a module: up, forward, down for infinity, then for the closest */
static void
make(unsigned cam, const uint16_t ends[6], uint16_t far, uint16_t near)
{
	static const uint32_t waits[LGA_CAMS] = { 65000, 0, 75000, 12000 };
	m = (struct model){ .cam = cam, .wait_us = waits[cam], .least = far < near ? far : near, .most = far < near ? near : far, .is = 50, .busy = 3 };
	m.asleep = cam != LGA_CAM_TELE;
	for (unsigned i = 0; i < 6; i++) {
		m.ends[2 * i] = (uint8_t)(ends[i] >> 8);
		m.ends[2 * i + 1] = (uint8_t)ends[i];
	}
}

static const uint16_t modules[LGA_CAMS][6] = {
	[LGA_CAM_MAIN] = { 900, 1000, 1100, 2900, 3000, 3100 },
	[LGA_CAM_TELE] = { 12000, 11000, 10000, 3100, 3000, 2900 },     /* closer is a smaller number */
	[LGA_CAM_FRONT] = { 5000, 5100, 5200, 9000, 9100, 9200 },
};

static void
lens_tests(void)
{
	for (unsigned cam = 0; cam < LGA_CAMS; cam++) {
		const uint16_t *ends = modules[cam], far = ends[1], near = ends[4];
		struct lga_lens l;
		uint8_t raw[12];
		uint16_t is = 0;
		if (cam == LGA_CAM_ULTRAWIDE) {
			m = (struct model){ .cam = cam };
			CHECK(IS(lga_lens_look(&board, cam, &l, raw), "this camera has no lens") && IS(lga_lens_on(&board, &l, &is), "the lens's travel") &&
			    lga_lens_off(&board, &l) == NULL && m.messages == 0, "the ultra-wide: nothing sent");
			continue;
		}
		for (unsigned turned = 0; turned <= (cam == LGA_CAM_MAIN ? 1u : 0u); turned++) {
			make(cam, ends, far, near);
			m.turned = turned;
			CHECK(lga_lens_look(&board, cam, &l, raw) == NULL && l.far == far && l.near == near && m.moves == 0 && !m.focus, "the factory's ends");
			CHECK(m.writes == (cam == LGA_CAM_MAIN ? 1u : 0u) && m.bad == 0, "a look tells the chip nothing");
		}
		CHECK(IS(lga_lens_to(&board, &l, 100), "the lens is not driven") && m.moves == 0, "not driven, not sent");
		CHECK(lga_lens_on(&board, &l, &is) == NULL && l.on && m.focus && m.target == far && l.place == LGA_LENS_FAR, "on, at infinity");
		if (cam == LGA_CAM_MAIN) {
			CHECK(m.middle && m.told_middle_first && m.correct == 0 && m.hold == 1 && !m.asleep && is <= far && is + (near - far) / 8 >= far, "its stabiliser in the middle");
		}
		CHECK(lga_lens_to(&board, &l, 768) == NULL && m.target == near, "the closest");
		CHECK(lga_lens_to(&board, &l, 1023) == NULL && m.target == near && l.place == 1023, "nothing beyond it");
		CHECK(lga_lens_to(&board, &l, 0xffffffff) == NULL && m.target == near && l.place == 1023, "whatever is asked");
		CHECK(lga_lens_to(&board, &l, 0) == NULL && m.target == far && l.place == 0, "nor beyond infinity");
		uint32_t last = far;
		bool even = true;
		for (uint32_t p = 16; p <= 768; p += 16) {
			CHECK(lga_lens_to(&board, &l, p) == NULL, "a place");
			const int step = ((int)m.target - (int)last) * (near > far ? 1 : -1), one = (near > far ? near - far : far - near) * 16 / 752;
			even = even && (p == 16 ? step == 0 : step >= one && step <= one + 1);
			last = m.target;
		}
		CHECK(even && last == near, "even steps from one end to the other");
		const unsigned moves = m.moves;
		const uint64_t before = m.us;
		CHECK(lga_lens_off(&board, &l) == NULL && !m.focus && !m.middle && !l.on && m.moves == moves + 1 && m.target == far && m.us >= before + 50000,
		    "off: to infinity, a rest, let go");
		CHECK((cam == LGA_CAM_TELE || m.asleep) && m.bad == 0, "asleep, and nothing else written");

		/* each message failing in turn */
		make(cam, ends, far, near);
		(void)lga_lens_look(&board, cam, &l, raw);
		(void)lga_lens_on(&board, &l, &is);
		(void)lga_lens_off(&board, &l);
		const unsigned all = m.messages;
		for (unsigned f = 1; f <= all; f++) {
			make(cam, ends, far, near);
			m.fail_message = f;
			const char *why = lga_lens_look(&board, cam, &l, raw);
			if (why == NULL) {
				why = lga_lens_on(&board, &l, &is);
				if (why != NULL) {
					CHECK(!m.focus && !m.middle && !l.on, "failed on the way: let go");
				} else {
					why = lga_lens_off(&board, &l);
				}
			} else {
				CHECK(m.moves == 0 && !m.focus, "failed at the look: untouched");
			}
			CHECK(IS(why, "planned") && m.bad == 0, "the failure said");
		}

		/* a lens that does not move, and a chip that is never ready */
		make(cam, ends, far, near);
		m.stuck = true;
		CHECK(lga_lens_look(&board, cam, &l, raw) == NULL, "a look at a stuck lens");
		if (cam != LGA_CAM_FRONT) {
			CHECK(IS(lga_lens_on(&board, &l, &is), "the lens did not go") && is == 50 && !m.focus && !m.middle && !l.on, "a stuck lens let go");
			make(cam, ends, far, near);
			m.busy = 1000;
			CHECK(IS(lga_lens_look(&board, cam, &l, raw), "the lens chip does not get ready") && m.writes == 0 && m.us < 300000, "never ready");
		}

		/* what the factory's memory may hold */
		static const struct { uint16_t e[6]; uint16_t far, near; } kinds[] = {
			{ { 700, 0xffff, 800, 2000, 0xffff, 2100 }, 700, 2000 }, { { 0xffff, 0xffff, 800, 0xffff, 0xffff, 2100 }, 800, 2100 },
			{ { 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff }, 0, 0 }, { { 0, 0, 0, 0, 0, 0 }, 0, 0 }, { { 1, 1000, 1, 1, 1063, 1 }, 0, 0 },
			{ { 1, 0, 1, 1, 1000, 1 }, 0, 0 }, { { 1, 0x4001, 1, 1, 1000, 1 }, 0, 0 },
		};
		for (unsigned i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
			make(cam, kinds[i].e, kinds[i].far, kinds[i].near);
			const char *why = lga_lens_look(&board, cam, &l, raw);
			if (kinds[i].near != 0) {
				CHECK(why == NULL && l.far == kinds[i].far && l.near == kinds[i].near, "forward, else up, else down");
			} else {
				CHECK(IS(why, "the factory's two ends") && IS(lga_lens_on(&board, &l, &is), "the lens's travel") && m.moves == 0, "no travel: not driven");
			}
		}
	}
	const uint16_t beyond[6] = { 1000, 1000, 1000, 4096, 4096, 4096 };
	struct lga_lens l;
	uint8_t raw[12];
	make(LGA_CAM_MAIN, beyond, 0, 0);
	CHECK(IS(lga_lens_look(&board, LGA_CAM_MAIN, &l, raw), "the factory's two ends"), "more than the main chip's sensor has");
}

/* what keeps the chips' own memories safe, asked of every register */
static void
may_tests(void)
{
	unsigned allowed[LGA_CAMS] = { 0 };
	for (unsigned cam = 0; cam <= LGA_CAMS; cam++) {
		for (uint32_t reg = 0; reg <= 0xffff; reg++) {
			const bool may = lga_lens_may(cam, (uint16_t)reg) != 0;
			if (cam < LGA_CAMS) {
				allowed[cam] += may;
			} else {
				CHECK(!may || reg != 0, "no such camera");
			}
		}
	}
	CHECK(allowed[LGA_CAM_MAIN] == 6 && allowed[LGA_CAM_ULTRAWIDE] == 0 && allowed[LGA_CAM_TELE] == 4 && allowed[LGA_CAM_FRONT] == 3, "so many registers and no more");
	CHECK(lga_lens_may(LGA_CAM_MAIN, 0x4000) == 0 && lga_lens_may(LGA_CAM_FRONT, 0x03) == 0 && lga_lens_may(LGA_CAM_FRONT, 0xae) == 0 &&
	    lga_lens_may(LGA_CAM_TELE, 0x0603) == 0 && lga_lens_may(LGA_CAM_TELE, 0x0300) == 0, "none that is kept for good");
	make(LGA_CAM_MAIN, modules[0], 1000, 3000);
	m.us = 100000;
	CHECK(lga_lens_wr(&board, LGA_CAM_MAIN, 0x4000, 0) != NULL && lga_lens_wr(&board, LGA_CAM_MAIN, 0xf01a, 0x21000) != NULL &&
	    lga_lens_wr(&board, LGA_CAM_MAIN, 0xf012, 1) != NULL && lga_lens_wr(&board, LGA_CAM_FRONT, 0x02, 0x80) != NULL &&
	    lga_lens_wr(&board, LGA_CAM_MAIN, 0xf01f, 0x80000000u) != NULL && m.messages == 0, "refused, whoever asks");
}

int
main(void)
{
	lens_tests();
	may_tests();
	printf("lga_lens_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
