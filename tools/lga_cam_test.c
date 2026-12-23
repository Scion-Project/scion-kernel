// SPDX-License-Identifier: MIT-0
/*
 * The Pixel 10's cameras powered up, asked who they are and powered down, on a computer (tools/lga-cam-test.sh, under the
 * sanitizers): drivers/camera/lga's hakios.slg51002.h, hakios.rt6160.h, hakios.lga_cam_rails.h, hakios.lga_cam_parts.h and
 * hakios.lga_cam_seq.h against a model of the two power chips, the pads and the four sensors. The model keeps its own table
 * of what each sensor must have, written from the stock tree a second time, and works out from the registers alone
 * whether a sensor would answer; it stops the test at any write to a register or a voltage that is not in its own list.
 * The script then builds this against copies of the headers with one mistake in each, and each must make it fail.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.lga_cam_seq.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
IS(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

#define EVENTS 256
struct model {
	uint8_t slg[0x4000];
	uint8_t rt[16];
	bool pad[32], io;                       /* the main power chip's pads and its supply */
	bool clock[4], reset[4], lens, front;
	bool woken[4];                          /* a Samsung sensor's two first words taken, in order */
	uint16_t page[4];
	uint64_t us, up_at[4], chip_at, bb_at, woken_at[4];
	unsigned bad, writes;
	/* how it fails */
	int fail_at, step;                      /* the nth switching fails; 0 none */
	uint8_t dead_ldo;                       /* never good */
	bool limited, deaf;
	uint16_t wrong_id;
	/* the order, as letters */
	char order[EVENTS];
};

static void
event(struct model *m, char what)
{
	size_t n = strlen(m->order);
	if (n + 1 < sizeof(m->order)) {
		m->order[n] = what;
	}
}

static bool
fails(struct model *m)
{
	return ++m->step == m->fail_at;
}

static const char *
slg_rd(void *ctx, uint16_t reg, uint8_t *v)
{
	struct model *m = ctx;
	if (!m->pad[8] || m->us < m->chip_at + 10000) {
		return "no answer from the power chip";
	}
	*v = m->slg[reg & 0x3fff];
	static const uint16_t base[] = { 0x2000, 0x2200, 0x2300, 0x2500, 0x2700, 0x2900, 0x3100 };
	for (unsigned i = 0; i < 7; i++) {
		if (reg == base[i] + 0xc1) {
			*v = (m->slg[0x110d] >> i & 1) && m->dead_ldo != i + 1 ? 2 : 0;
			if (m->limited && m->slg[0x110d] >> i & 1) {
				*v |= 1;
			}
		}
	}
	return NULL;
}

static const char *
slg_wr(void *ctx, uint16_t reg, uint8_t v)
{
	/* by hand: (mV - 1200) / 10 of the first five, (mV - 400) / 5 of the two others */
	static const struct { uint16_t reg; uint8_t v; } volts[] = {
		{ 0x2000, 170 }, { 0x2200, 165 }, { 0x2300, 165 }, { 0x2500, 170 }, { 0x2700, 180 }, { 0x2900, 160 }, { 0x3100, 140 },
	};
	static const char names[] = "1234567";
	struct model *m = ctx;
	bool known = false;
	if (!m->pad[8]) {
		return "no answer from the power chip";
	}
	m->writes++;
	if (fails(m)) {
		return "planned";
	}
	for (unsigned i = 0; i < 7; i++) {
		known |= reg == volts[i].reg && v == volts[i].v && !(m->slg[0x110d] >> i & 1);
	}
	if (reg == 0x110d) {
		uint8_t change = v ^ m->slg[reg];
		known = (v & 0x80) == 0 && change != 0 && (change & (change - 1)) == 0;
		for (unsigned i = 0; i < 7; i++) {
			if (change >> i & 1) {
				event(m, names[i]);
				/* never enabled before its input is there or at another voltage */
				if ((v >> i & 1) && (m->slg[volts[i].reg] != volts[i].v || !m->pad[i < 5 ? 9 : 15])) {
					m->bad++;
				}
			}
		}
	}
	if (reg == 0x1710 || reg == 0x1711) {
		known = v <= 1;
		event(m, reg == 0x1710 ? 'x' : 'y');
	}
	if (!known) {
		m->bad++;
	}
	m->slg[reg & 0x3fff] = v;
	return NULL;
}

static const char *
rt_rd(void *ctx, uint8_t reg, uint8_t *v)
{
	struct model *m = ctx;
	if (!m->pad[9] || m->us < m->bb_at + 100) {
		return "no answer from the converter";
	}
	*v = m->rt[reg & 15];
	return NULL;
}

static const char *
rt_wr(void *ctx, uint8_t reg, uint8_t v)
{
	struct model *m = ctx;
	if (!m->pad[9]) {
		return "no answer from the converter";
	}
	if (!((reg == 5 && v == 47) || (reg == 1 && v == (m->rt[1] | 8)))) {
		m->bad++;
	}
	m->rt[reg & 15] = v;
	return NULL;
}

static const char *
pmic_pad(void *ctx, uint16_t pad, bool high)
{
	struct model *m = ctx;
	if (fails(m)) {
		return "planned";
	}
	if (pad != 2 && pad != 5 && pad != 8 && pad != 9 && pad != 15) {
		m->bad++;
		return "bad pad";
	}
	event(m, pad == 2 ? 'a' : pad == 5 ? 'd' : pad == 8 ? 'S' : pad == 9 ? 'B' : 'L');
	if (pad == 9 && high) {                 /* its registers do not live through being off */
		m->rt[1] = 0x01;
		m->rt[5] = 0x33;
		m->bb_at = m->us;
	}
	if (pad == 8) {
		m->chip_at = m->us;
		m->slg[0x110d] = 0;
		m->slg[0x1710] = m->slg[0x1711] = 0;
	}
	m->pad[pad] = high;
	return NULL;
}

static const char *
io(void *ctx, bool on)
{
	struct model *m = ctx;
	if (fails(m)) {
		return "planned";
	}
	event(m, 'I');
	m->io = on;
	return NULL;
}

static void
wait_us(void *ctx, uint32_t us)
{
	((struct model *)ctx)->us += us;
}

/* which of the four, told by what the part says of its clock and reset pads alone */
static int
which(const struct lga_cam_part *p)
{
	if (p->mclk == 2 && p->mclk_pad == 1 && !p->reset_lsioe && p->reset_pad == 13) return 0;
	if (p->mclk == 1 && p->mclk_pad == 0 && p->reset_lsioe && p->reset_pad == 10) return 1;
	if (p->mclk == 6 && p->mclk_pad == 5 && !p->reset_lsioe && p->reset_pad == 21) return 2;
	if (p->mclk == 3 && p->mclk_pad == 2 && p->reset_lsioe && p->reset_pad == 6) return 3;
	return -1;
}

/* the supplies a sensor needs, by the stock tree */
static bool
fed(const struct model *m, int cam)
{
	static const uint8_t ldos[4] = { 0x09, 0x22, 0x5c, 0x00 };
	bool ok = m->pad[8] && m->pad[9] && m->pad[15] && m->io && m->rt[5] == 47 && (m->rt[1] & 8) &&
	    (m->slg[0x110d] & ldos[cam]) == ldos[cam];
	if (cam == 0) {
		ok = ok && m->pad[2] && m->pad[5];
	}
	if (cam == 3) {
		ok = ok && m->slg[0x1710] == 1 && m->slg[0x1711] == 1;
	}
	return ok;
}

static const char *
reset(void *ctx, const struct lga_cam_part *p, bool on)
{
	struct model *m = ctx;
	int cam = which(p);
	event(m, 'R');
	if (cam < 0) {
		m->bad++;
		return "bad part";
	}
	if (on && !(fed(m, cam) && m->clock[cam])) {
		m->bad++;                       /* released before it was fed and clocked */
	}
	m->reset[cam] = on;
	m->up_at[cam] = m->us;
	m->woken[cam] = false;
	m->page[cam] = 0;
	return fails(m) ? "planned" : NULL;     /* the pad may have moved all the same */
}

static const char *
sensor_clock(void *ctx, const struct lga_cam_part *p, bool on)
{
	struct model *m = ctx;
	int cam = which(p);
	event(m, 'C');
	if (cam < 0) {
		m->bad++;
		return "bad part";
	}
	m->clock[cam] = on;
	return fails(m) ? "planned" : NULL;
}

static const char *
lens(void *ctx, bool on)
{
	struct model *m = ctx;
	event(m, 'M');
	m->lens = on;
	return fails(m) ? "planned" : NULL;
}

static const char *
front(void *ctx, bool on)
{
	struct model *m = ctx;
	event(m, 'F');
	m->front = on;
	return fails(m) ? "planned" : NULL;
}

static const char *
message(void *ctx, uint8_t bus, uint8_t addr, const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx)
{
	struct model *m = ctx;
	static const struct { uint8_t bus, addr; uint32_t ready, first; } at[4] = {
		{ 1, 0x10, 10500, 10000 }, { 13, 0x1a, 1000, 0 }, { 3, 0x10, 2000, 3000 }, { 8, 0x10, 2000, 3000 },
	};
	for (unsigned cam = 0; cam < 4; cam++) {
		if (at[cam].bus != bus || at[cam].addr != addr) {
			continue;
		}
		if (m->deaf || !fed(m, (int)cam) || !m->clock[cam] || !m->reset[cam] || m->us < m->up_at[cam] + at[cam].ready) {
			return "the device did not answer";
		}
		uint16_t reg = (uint16_t)(tx[0] << 8 | tx[1]);
		if (nrx == 0) {
			if (cam == 1 || ntx != 4) {
				m->bad++;
				return NULL;
			}
			uint16_t v = (uint16_t)(tx[2] << 8 | tx[3]);
			if (reg == 0xfcfc) {
				m->page[cam] = v;
			} else if (reg == 0x6010 && v == 1 && m->page[cam] == 0x4000) {
				m->woken[cam] = true;
				m->woken_at[cam] = m->us;
			} else {
				m->bad++;
			}
			return NULL;
		}
		if (ntx != 2) {
			m->bad++;
		}
		memset(rx, 0, nrx);
		if (cam == 1) {
			if (nrx == 1) {
				rx[0] = reg == 0x16 ? 0x07 : reg == 0x17 ? 0x12 : 0;
			}
		} else if (nrx == 2 && reg == 0 && m->woken[cam] && m->us >= m->woken_at[cam] + at[cam].first) {
			uint16_t id = cam == 0 ? 0x08e8 : 0x30a1;
			rx[0] = (uint8_t)(id >> 8);
			rx[1] = (uint8_t)id;
		}
		if (m->wrong_id) {
			rx[0] = (uint8_t)(m->wrong_id >> 8);
		}
		return NULL;
	}
	return "nothing at that address";
}

struct bench {
	struct model m;
	struct lga_cam_power p;
	struct lga_cam_board b;
};

static void
make(struct bench *t)
{
	memset(t, 0, sizeof(*t));
	struct model *m = &t->m;
	m->us = 1000000;
	m->slg[0x1105] = 0x03;
	m->slg[0x1106] = 0x31;
	m->slg[0x1107] = 0xb1;
	static const uint16_t base[] = { 0x2000, 0x2200, 0x2300, 0x2500, 0x2700, 0x2900, 0x3100 };
	for (unsigned i = 0; i < 7; i++) {
		m->slg[base[i]] = 100;
		m->slg[base[i] + 0x60] = 10;
		m->slg[base[i] + 0x61] = 200;
	}
	m->rt[3] = 0xa3;
	t->p = (struct lga_cam_power){ .pmic_pad = pmic_pad, .io = io, .wait_us = wait_us, .ctx = m, .slg = { slg_rd, slg_wr, m },
		.converter = { rt_rd, rt_wr, m } };
	t->b = (struct lga_cam_board){ .reset = reset, .clock = sensor_clock, .lens_reset = lens, .link_front = front, .message = message,
		.ctx = m, .power = &t->p };
}

/* nothing of the cameras has power, nothing is let run */
static bool
dark(const struct model *m)
{
	for (int i = 0; i < 4; i++) {
		if (m->clock[i] || m->reset[i]) {
			return false;
		}
	}
	return !m->pad[2] && !m->pad[5] && !m->pad[8] && !m->pad[9] && !m->pad[15] && !m->io && !m->lens && !m->front;
}

static void
chip_tests(void)
{
	struct bench t;
	uint32_t pattern;
	uint8_t id = 0;
	unsigned allowed = 0;
	for (unsigned reg = 0; reg < 0x10000; reg++) {
		for (unsigned v = 0; v < 256; v++) {
			allowed += slg_may_put((uint16_t)reg, (uint8_t)v);
		}
	}
	CHECK(allowed == 128 + 2 + 2 + 7, "every value of every register: LDOs 1 to 7 on or off, two switches, seven voltages");
	CHECK(!slg_may_put(0x110d, 0x80) && !slg_may_put(0x3200, 114), "LDO 8 neither on nor set");
	make(&t);
	t.m.pad[8] = true;
	CHECK(slg_open(&t.p.slg, &pattern) == NULL && pattern == 0xb13103, "the power chip known");
	t.m.slg[0x1105] = 0x01;
	t.m.slg[0x1106] = 0xda;
	t.m.slg[0x1107] = 0xaf;
	CHECK(IS(slg_open(&t.p.slg, &pattern), "the cameras' power chip is the early revision, which needs settings this driver does not have") &&
	    pattern == 0xafda01, "the early revision refused");
	t.m.slg[0x1107] = 0;
	CHECK(IS(slg_open(&t.p.slg, &pattern), "the chip at the cameras' power chip's address is not the one expected"), "another chip refused");
	t.m.pad[9] = true;
	CHECK(slg_ldo(&t.p.slg, 1, true) == NULL && t.m.slg[0x2000] == 170 && t.m.slg[0x110d] == 1, "LDO 1 at 2.9 V, on");
	unsigned writes = t.m.writes;
	CHECK(slg_ldo(&t.p.slg, 1, true) == NULL && t.m.writes == writes, "on already: nothing written");
	t.m.slg[0x2000] = 99;
	CHECK(IS(slg_ldo(&t.p.slg, 1, true), "a camera supply is on at another voltage: left alone") && t.m.writes == writes, "on at another voltage: left");
	t.m.slg[0x2061 + 0x200] = 164;
	CHECK(IS(slg_ldo(&t.p.slg, 2, true), "the camera's voltage is outside the limits its power chip holds") && t.m.writes == writes, "above the chip's limit");
	t.m.slg[0x2061 + 0x200] = 165;
	t.m.slg[0x2060 + 0x200] = 166;
	CHECK(slg_ldo(&t.p.slg, 2, true) != NULL && t.m.writes == writes, "below its other limit");
	CHECK(slg_ldo(&t.p.slg, 8, true) != NULL && slg_ldo(&t.p.slg, 0, true) != NULL && slg_switch(&t.p.slg, 3, true) != NULL &&
	    slg_switch(&t.p.slg, 0, true) != NULL && t.m.writes == writes, "no LDO 8 or 0, no switch 3 or 0");
	CHECK(slg_ldo_good(&t.p.slg, 1) == NULL && IS(slg_ldo_good(&t.p.slg, 2), "a camera supply did not come up"), "up, and not up");
	t.m.limited = true;
	CHECK(IS(slg_ldo_good(&t.p.slg, 1), "a camera supply is at its current limit"), "at its limit");
	CHECK(slg_ldo(&t.p.slg, 1, false) == NULL && t.m.slg[0x110d] == 0 && t.m.bad == 0, "off");

	t.m.rt[3] = 0xb3;
	CHECK(IS(rt6160_set(&t.p.converter, &id), "the chip at the cameras' converter's address is not an RT6160") && id == 0xb3 && t.m.rt[5] != 47,
	    "the RT6166 not written to");
	t.m.rt[3] = 0xa3;
	t.m.rt[1] = 0x41;
	CHECK(rt6160_set(&t.p.converter, &id) == NULL && t.m.rt[5] == 47 && t.m.rt[1] == 0x49, "3.2 V, its mode, the other bits kept");
	CHECK(t.m.bad == 0, "no write that is not in the model's own list");
}

static void
camera_tests(void)
{
	/* the order, from the stock tree by hand: S the chip, B L I the shared, digits LDOs, d a the main's pads, x y the switches,
	 * M the lens chip, F the port's switch, C the clock, R the reset */
	static const char *const order[LGA_CAMS] = {
		"SBLIda41CR" "RC14daILBS", "SBLI62CR" "RC26ILBS", "SBLI7543MCR" "RCM3457ILBS", "SBLIxyFCR" "RCFyxILBS",
	};
	static const uint16_t ids[LGA_CAMS] = { 0x08e8, 0x0712, 0x30a1, 0x30a1 };
	struct bench t;
	uint16_t id;
	for (unsigned cam = 0; cam < LGA_CAMS; cam++) {
		const struct lga_cam_part *part = lga_cam_part(cam);
		struct lga_cam_state s = { 0, 0 };
		make(&t);
		CHECK(lga_cam_up(&t.b, part, &s) == NULL && which(part) == (int)cam && fed(&t.m, (int)cam), "up");
		CHECK(t.m.front == (cam == LGA_CAM_FRONT) && t.m.lens == (cam == LGA_CAM_TELE), "the switch and the lens chip only for theirs");
		CHECK(lga_cam_ask(&t.b, part, &id) == NULL && id == ids[cam], "its number");
		t.m.wrong_id = 0x5500;
		CHECK(IS(lga_cam_ask(&t.b, part, &id), "the sensor's number is not the one expected") && id >> 8 == 0x55, "another number: said, and given");
		t.m.deaf = true;
		CHECK(IS(lga_cam_ask(&t.b, part, &id), "the device did not answer") && id == 0, "no answer");
		CHECK(lga_cam_down(&t.b, part, &s) == NULL && dark(&t.m) && s.supplies == 0 && s.acts == 0, "down, all of it");
		CHECK(strcmp(t.m.order, order[cam]) == 0, "in the stock order, both ways");
		if (strcmp(t.m.order, order[cam]) != 0) {
			printf("     %s: %s, not %s\n", part->name, t.m.order, order[cam]);
		}
		CHECK(t.m.bad == 0, "no write outside the model's list, no reset released too early");
		CHECK(lga_cam_down(&t.b, part, &s) == NULL && strcmp(t.m.order, order[cam]) == 0, "down again does nothing");

		/* each switching failing in turn, on the way up: all that was on is off again */
		int steps = 0;
		for (int at = 1; at < 40; at++) {
			struct lga_cam_state f = { 0, 0 };
			make(&t);
			t.m.fail_at = at;
			const char *why = lga_cam_up(&t.b, part, &f);
			if (why == NULL) {
				break;
			}
			steps++;
			CHECK(IS(why, "planned") && dark(&t.m) && f.supplies == 0 && f.acts == 0 && lga_cam_rails_idle(&t.p) && t.m.bad == 0,
			    "a step that fails on the way up leaves nothing on");
		}
		CHECK(steps >= 9, "every step was failed once");
	}
	CHECK(lga_cam_part(LGA_CAMS) == NULL, "no fifth camera");
	make(&t);
	t.m.dead_ldo = 6;
	struct lga_cam_state s = { 0, 0 };
	CHECK(IS(lga_cam_up(&t.b, lga_cam_part(LGA_CAM_ULTRAWIDE), &s), "a camera supply did not come up") && dark(&t.m) && !t.m.bad &&
	    strchr(t.m.order, '2') == NULL, "an LDO that does not come up stops it there");
	make(&t);
	t.m.rt[3] = 0xb3;
	CHECK(IS(lga_cam_up(&t.b, lga_cam_part(LGA_CAM_FRONT), &s), "the chip at the cameras' converter's address is not an RT6160") &&
	    dark(&t.m) && strcmp(t.m.order, "SBBS") == 0, "a converter that is another chip is switched off again");
}

/* two cameras at once: what they share stays for the one that is left */
static void
sharing_tests(void)
{
	struct bench t;
	struct lga_cam_state main_ = { 0, 0 }, tele = { 0, 0 };
	uint16_t id;
	bool switched;
	make(&t);
	CHECK(lga_cam_up(&t.b, lga_cam_part(LGA_CAM_MAIN), &main_) == NULL && lga_cam_up(&t.b, lga_cam_part(LGA_CAM_TELE), &tele) == NULL, "both up");
	CHECK(lga_cam_down(&t.b, lga_cam_part(LGA_CAM_MAIN), &main_) == NULL, "the main down");
	CHECK(lga_cam_ask(&t.b, lga_cam_part(LGA_CAM_TELE), &id) == NULL && id == 0x30a1, "the telephoto still answers");
	CHECK(!t.m.pad[2] && !t.m.pad[5] && t.m.slg[0x110d] == 0x5c, "the main's own supplies are off");
	CHECK(lga_cam_down(&t.b, lga_cam_part(LGA_CAM_TELE), &tele) == NULL && dark(&t.m) && !t.m.bad, "and then everything");
	CHECK(lga_cam_rail(&t.p, LGA_CAM_BB, false, &switched) != NULL && lga_cam_rail(&t.p, LGA_CAM_RAILS, true, &switched) != NULL, "one off too often; none such");

	make(&t);
	memset(&main_, 0, sizeof(main_));
	CHECK(lga_cam_up(&t.b, lga_cam_part(LGA_CAM_MAIN), &main_) == NULL, "up");
	t.m.fail_at = t.m.step + 3;             /* the first LDO's switching off */
	CHECK(IS(lga_cam_down(&t.b, lga_cam_part(LGA_CAM_MAIN), &main_), "planned") && dark(&t.m), "a failure on the way down is said, the rest still goes off");

	make(&t);
	CHECK(lga_cam_rail(&t.p, LGA_CAM_BB, true, &switched) == NULL && switched && lga_cam_rail(&t.p, LGA_CAM_BB, true, &switched) == NULL && !switched, "a second user");
	CHECK(lga_cam_rail(&t.p, LGA_CAM_LDO1, true, &switched) == NULL && t.p.chip_open, "an LDO");
	CHECK(lga_cam_rails_off(&t.p) == NULL && dark(&t.m) && lga_cam_rails_idle(&t.p) && !t.p.chip_open && !t.m.bad, "all off, whoever used it");
	CHECK(strcmp(t.m.order, "SB11BS") == 0, "the last on first off");
}

int
main(void)
{
	chip_tests();
	camera_tests();
	sharing_tests();
	printf("lga_cam_test: %d checks, %d failed\n", checks, failed);
	return failed ? 1 : 0;
}
