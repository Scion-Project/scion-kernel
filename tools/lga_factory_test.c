/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/lga_factory_test.c: the Pixel 10's camera modules' factory measurements, read and judged
 * (drivers/camera/lga/factory/hakios.lga_factory.h), against models of the four memories on this machine. The numbers are made
 * up here: a lens's fall-off, three lights. No phone's are in this repository.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.lga_factory.h"

static int failures, checks;

#define CHECK(ok, ...) do { \
	checks++; \
	if (!(ok)) { \
		failures++; \
		printf("FAIL: "); \
		printf(__VA_ARGS__); \
		printf("\n"); \
	} \
} while (0)

static struct model {
	unsigned cam;
	uint8_t memory[0x1800];
	bool turned;                            /* the main chip's words the other way round */
	uint32_t at;
	unsigned messages, writes, bad, fail_message, busy;
	uint64_t us;
	uint32_t wait_us;
} m;

static void
wait_us(void *ctx, uint32_t us)
{
	(void)ctx;
	m.us += us;
}

/* only what may be read: the lights and the grids. The memory's head has the serial number */
static bool
may_read(uint32_t at, size_t n)
{
	return (at >= 0x34 && at + n <= 0x60) || (at >= 0xb8 && at + n <= 0x7a4);
}

static const char *
message(void *ctx, uint8_t bus, uint8_t addr, const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx)
{
	static const uint8_t buses[LGA_CAMS] = { [LGA_CAM_MAIN] = 1, [LGA_CAM_ULTRAWIDE] = 13, [LGA_CAM_TELE] = 3, [LGA_CAM_FRONT] = 8 };
	static const uint8_t addrs[LGA_CAMS] = { [LGA_CAM_MAIN] = 0x24, [LGA_CAM_ULTRAWIDE] = 0x50, [LGA_CAM_TELE] = 0x61, [LGA_CAM_FRONT] = 0x51 };
	const uint32_t reg = (uint32_t)tx[0] << 8 | tx[1];
	(void)ctx;
	if (++m.messages == m.fail_message) {
		return "planned";
	}
	m.bad += bus != buses[m.cam] || addr != addrs[m.cam] || ntx < 2 || ntx + nrx > 16 || m.us < m.wait_us;
	if (m.cam == LGA_CAM_MAIN) {
		if (ntx == 6) {                 /* where to read from, the one thing written */
			const uint32_t v = (uint32_t)tx[2] << 24 | (uint32_t)tx[3] << 16 | (uint32_t)tx[4] << 8 | tx[5];
			m.bad += reg != 0x3000 || (v & ~0xfffu) != 0x84000 || nrx != 0 || (v & 1) != 0;
			m.at = (v & 0xfff) * 2;
			m.writes++;
		} else if (reg == 0xf100) {
			memset(rx, 0, nrx);
			rx[3] = m.busy != 0;
			m.busy -= m.busy != 0;
		} else {
			m.bad += ntx != 2 || reg != 0x4000 || nrx != 4 || !may_read(m.at, nrx);
			for (unsigned i = 0; m.bad == 0 && i < 4; i++) {
				rx[i] = m.memory[m.at + (m.turned ? 3 - i : i)];
			}
			m.at += 4;
		}
		return NULL;
	}
	m.writes += ntx != 2;
	if (m.cam == LGA_CAM_TELE && reg == 0x0201) {
		rx[0] = m.busy == 0;
		m.busy -= m.busy != 0;
		return NULL;
	}
	const uint32_t at = m.cam == LGA_CAM_TELE ? reg - 0xc000 : reg;
	m.bad += ntx != 2 || nrx == 0 || !may_read(at, nrx);
	if (m.bad == 0) {
		memcpy(rx, m.memory + at, nrx);
	}
	return NULL;
}

static struct lga_cam_power power = { .wait_us = wait_us };
static const struct lga_cam_board board = { .message = message, .power = &power };

static void
put(uint32_t at, uint32_t v)
{
	m.memory[at] = (uint8_t)(v >> 8);
	m.memory[at + 1] = (uint8_t)v;
}

static void
sum(uint32_t at, uint32_t n)
{
	uint32_t s = 0;
	for (uint32_t i = 0; i < n; i++) {
		s += m.memory[at + i];
	}
	put(at + n, s & 0xffff);
}

static double
light_at(unsigned c, unsigned i)
{
	const double x = ((int)(i % 17) - 8.4) / 8, y = ((int)(i / 17) - 5.8) / 8;
	const double fall = c == 0 ? 0.45 : c == 3 ? 0.33 : 0.38;
	return 1 / (1 + fall * (x * x + y * y)) / (1 + fall * (x * x + y * y) * 0.4);
}

/* a module as it might be; gain: the grid the other way up */
static void
make(unsigned cam, bool gain)
{
	static const uint32_t waits[LGA_CAMS] = { [LGA_CAM_MAIN] = 65000, [LGA_CAM_TELE] = 75000, [LGA_CAM_FRONT] = 12000 };
	static const uint16_t lights[3][4] = { { 410, 800, 806, 560 }, { 520, 799, 805, 440 }, { 640, 801, 807, 350 } };
	m = (struct model){ .cam = cam, .wait_us = waits[cam], .busy = cam == LGA_CAM_MAIN || cam == LGA_CAM_TELE ? 3 : 0 };
	memset(m.memory, 0xff, sizeof(m.memory));
	for (unsigned k = 0; k < 3; k++) {
		const uint32_t green = lights[k][1] + lights[k][2], at = 0x34 + 14 * k;
		for (unsigned i = 0; i < 4; i++) {
			put(at + 2 * i, lights[k][i]);
		}
		put(at + 8, lights[k][0] * 2048u / green);
		put(at + 10, lights[k][3] * 2048u / green);
		if (cam == LGA_CAM_FRONT || cam == LGA_CAM_ULTRAWIDE) {
			sum(at, 12);
		}
	}
	for (unsigned c = 0; c < 4; c++) {
		for (unsigned i = 0; i < 221; i++) {
			const double v = light_at(c, i);
			put(0xb8 + 442 * c + 2 * i, (uint32_t)(gain ? 1024 / v : 900 * v));
		}
	}
	if (cam == LGA_CAM_FRONT) {
		sum(0xb8, 1768);
	}
}

static const char *
look(struct lga_factory_facts *f, enum lga_factory_doubt *white, enum lga_factory_doubt *grid)
{
	struct lga_factory_raw raw;
	memset(&raw, 0xa5, sizeof(raw));
	const char *why = lga_factory_read(&board, m.cam, &raw);
	if (why == NULL) {
		lga_factory_judge(m.cam, &raw, f, white, grid);
	}
	return why;
}

static bool
nothing(const void *p, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (((const uint8_t *)p)[i] != 0) {
			return false;
		}
	}
	return true;
}

static void
good_tests(void)
{
	static struct lga_factory_facts f;
	enum lga_factory_doubt white, grid;
	for (unsigned cam = 0; cam < LGA_CAMS; cam++) {
		for (unsigned kind = 0; kind < 4; kind++) {
			const bool gain = (kind & 1) != 0;
			make(cam, gain);
			m.turned = (kind & 2) != 0;
			if (m.turned && cam != LGA_CAM_MAIN) {
				continue;
			}
			CHECK(look(&f, &white, &grid) == NULL && m.bad == 0, "camera %u: read, %u stray messages", cam, m.bad);
			CHECK(m.writes == (cam == LGA_CAM_MAIN ? 2u : 0u), "camera %u: %u writes", cam, m.writes);
			CHECK(white == LGA_FACTORY_GOOD && f.white_good == 1, "camera %u, kind %u: white: %s", cam, kind, lga_factory_doubt_is(white));
			CHECK(grid == LGA_FACTORY_GOOD && f.grid_is == (gain ? LGA_FACTORY_GAIN : LGA_FACTORY_BRIGHTNESS), "camera %u, kind %u: grid %u: %s", cam,
			    kind, f.grid_is, lga_factory_doubt_is(grid));
			CHECK(f.white[0][0] == 410 * 2048 / 1606 && f.white[2][1] == 350 * 2048 / 1608, "camera %u: the lights %u %u", cam, f.white[0][0], f.white[2][1]);
			for (unsigned i = 0; i < 4 * 221; i++) {
				const double v = light_at(i / 221, i % 221);
				CHECK(f.grid[i / 221][i % 221 / 17][i % 17] == (uint16_t)(gain ? 1024 / v : 900 * v), "camera %u: point %u", cam, i);
			}
			CHECK(f.bytes == sizeof(f), "its size");
		}
		make(cam, false);
		m.fail_message = ~0u;
		(void)look(&f, &white, &grid);
		const unsigned all = m.messages;
		for (unsigned n = 1; n <= all; n += n < 12 ? 1 : 17) {
			make(cam, false);
			m.fail_message = n;
			const char *why = look(&f, &white, &grid);
			CHECK(why != NULL && strcmp(why, "planned") == 0 && m.messages == n, "camera %u: message %u failing", cam, n);
		}
	}
}

/* one thing wrong, and only that piece is lost */
static void
doubt_tests(void)
{
	static const struct { unsigned cam; uint32_t at, value; enum lga_factory_doubt white, grid; } bad[] = {
		{ LGA_CAM_TELE, 0x34, 0xffff, LGA_FACTORY_EMPTY, LGA_FACTORY_GOOD }, { LGA_CAM_TELE, 0x5a, 0, LGA_FACTORY_EMPTY, LGA_FACTORY_GOOD },
		{ LGA_CAM_FRONT, 0x34, 411, LGA_FACTORY_SUM, LGA_FACTORY_GOOD }, { LGA_CAM_ULTRAWIDE, 0x5c, 7, LGA_FACTORY_SUM, LGA_FACTORY_GOOD },
		{ LGA_CAM_TELE, 0x5c, 7, LGA_FACTORY_GOOD, LGA_FACTORY_GOOD },          /* no sum there on this one */
		{ LGA_CAM_TELE, 0x34, 600, LGA_FACTORY_RATIO, LGA_FACTORY_GOOD }, { LGA_CAM_MAIN, 0x34, 600, LGA_FACTORY_RATIO, LGA_FACTORY_GOOD },
		{ LGA_CAM_TELE, 0x4c, 900, LGA_FACTORY_RATIO, LGA_FACTORY_GOOD },
		{ LGA_CAM_TELE, 0x100, 0xffff, LGA_FACTORY_GOOD, LGA_FACTORY_EMPTY }, { LGA_CAM_TELE, 0x79e, 0, LGA_FACTORY_GOOD, LGA_FACTORY_EMPTY },
		{ LGA_CAM_FRONT, 0x7a0, 1, LGA_FACTORY_GOOD, LGA_FACTORY_SUM }, { LGA_CAM_TELE, 0x7a0, 1, LGA_FACTORY_GOOD, LGA_FACTORY_GOOD },
		{ LGA_CAM_TELE, 0x272 + 200, 60, LGA_FACTORY_GOOD, LGA_FACTORY_STEP }, { LGA_CAM_MAIN, 0x5e6 + 440, 2000, LGA_FACTORY_GOOD, LGA_FACTORY_STEP },
	};
	static struct lga_factory_facts f;
	enum lga_factory_doubt white, grid;
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		make(bad[i].cam, false);
		put(bad[i].at, bad[i].value);
		CHECK(look(&f, &white, &grid) == NULL && white == bad[i].white && grid == bad[i].grid, "%zu: white %s, grid %s", i, lga_factory_doubt_is(white),
		    lga_factory_doubt_is(grid));
		CHECK(f.white_good == (white == LGA_FACTORY_GOOD) && (f.white_good || nothing(f.white, sizeof(f.white))), "%zu: doubtful lights given", i);
		CHECK((f.grid_is != 0) == (grid == LGA_FACTORY_GOOD) && (f.grid_is || nothing(f.grid, sizeof(f.grid))), "%zu: a doubtful grid given", i);
	}
	for (unsigned kind = 0; kind < 6; kind++) {
		make(LGA_CAM_TELE, false);
		for (unsigned i = 0; i < 4 * 221; i++) {
			const double v = light_at(i / 221, i % 221), x = i % 17, y = i % 221 / 17;
			const double is = kind == 0 ? 900 : kind == 1 ? 900 - 40 * x : kind == 2 ? 300 + 60 * y : kind == 3 ? 900 * pow(v, 3.4) :
			    kind == 4 ? (i / 221 == 3 ? 900 / v : 900 * v) : 20000;
			put(0xb8 + 2 * i, (uint32_t)(is < 1 ? 1 : is));
		}
		CHECK(look(&f, &white, &grid) == NULL && white == LGA_FACTORY_GOOD && f.grid_is == 0 && nothing(f.grid, sizeof(f.grid)) &&
		    grid == (kind == 0 || kind == 3 || kind == 5 ? LGA_FACTORY_FLAT : LGA_FACTORY_MIDDLE), "no lens's grid, kind %u: %s", kind, lga_factory_doubt_is(grid));
	}
	make(LGA_CAM_TELE, false);                      /* the three lights the other way round */
	for (unsigned i = 0; i < 12; i++) {
		const uint8_t v = m.memory[0x34 + i];
		m.memory[0x34 + i] = m.memory[0x50 + i];
		m.memory[0x50 + i] = v;
	}
	CHECK(look(&f, &white, &grid) == NULL && white == LGA_FACTORY_ORDER, "a warmer light that is bluer");
	make(LGA_CAM_TELE, false);                      /* only the blue of two of them */
	put(0x34 + 6, 440), put(0x34 + 10, 440 * 2048u / 1606), put(0x42 + 6, 560), put(0x42 + 10, 560 * 2048u / 1604);
	CHECK(look(&f, &white, &grid) == NULL && white == LGA_FACTORY_ORDER, "a warmer light with more blue");
	for (unsigned cam = 0; cam < LGA_CAMS; cam++) {
		make(cam, false);
		memset(m.memory, 0xff, sizeof(m.memory));
		CHECK(look(&f, &white, &grid) == NULL && white == LGA_FACTORY_EMPTY && grid == LGA_FACTORY_EMPTY, "camera %u: an empty memory", cam);
		make(cam, false);
		srand(cam + 1);
		for (size_t i = 0; i < sizeof(m.memory); i++) {
			m.memory[i] = (uint8_t)rand();
		}
		CHECK(look(&f, &white, &grid) == NULL && !f.white_good && f.grid_is == 0, "camera %u: noise believed", cam);
	}
	make(LGA_CAM_MAIN, false);
	m.busy = 1000;
	CHECK(look(&f, &white, &grid) != NULL && m.writes == 0, "a chip that is never ready");
}

int
main(void)
{
	good_tests();
	doubt_tests();
	printf("lga_factory_test: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
