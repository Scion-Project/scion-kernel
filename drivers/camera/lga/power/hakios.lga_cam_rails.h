/* SPDX-License-Identifier: MIT-0 */
/*
 * The supplies behind the Pixel 10's four cameras, by name, and who still needs each: two of the cameras share some, and
 * all four share the first three, so a supply goes off with its last user and not before.
 *
 *   lga_cam_rail()        one user more or less of a supply. The first user of any opens the power chip first (its pad
 *                         high, 10 ms, its number read), the last one of all closes it
 *   lga_cam_rails_off()   everything that is on, off, whoever used it, and the chip closed: for when something failed
 *
 * Voltages are not here and cannot be asked for: each supply has one, held by the file that can set it (hakios.cpm_cam.h,
 * hakios.slg51002.h, hakios.rt6160.h).
 *
 * Plain C; tools/lga_cam_test.c runs it against a model of the supplies (tools/lga-cam-test.sh).
 *
 * Sources: the phone's stock device tree, Google's factory image CP3A.261005.005 (which supply hangs on what; 2 ms for the two
 * converters); Google's GPL-2.0 SLG51002 driver for the 10 ms after its pad goes high, a fact. Not yet run on a phone.
 */
#ifndef _HAKIOS_LGA_CAM_RAILS_H_
#define _HAKIOS_LGA_CAM_RAILS_H_

#include "hakios.cpm_cam.h"
#include "hakios.rt6160.h"
#include "hakios.slg51002.h"

enum lga_cam_rail {
	LGA_CAM_BB,                             /* 3.2 V: in front of LDOs 1 to 5 */
	LGA_CAM_BUCK,                           /* 1.35 V: in front of LDOs 6 to 8 */
	LGA_CAM_IO,                             /* 1.85 V: every sensor's interface, and their buses' pull-ups */
	LGA_CAM_VDIG, LGA_CAM_VANA,             /* the main camera's own regulators, switched by a pad each */
	LGA_CAM_LDO1, LGA_CAM_LDO2, LGA_CAM_LDO3, LGA_CAM_LDO4, LGA_CAM_LDO5, LGA_CAM_LDO6, LGA_CAM_LDO7,
	LGA_CAM_SW1, LGA_CAM_SW2,               /* the front camera's supplies; its focus motor's */
	LGA_CAM_RAILS
};

#define LGA_CAM_CONVERTER_US    2000
#define LGA_CAM_CHIP_US         10000

struct lga_cam_power {
	const char *(*pmic_pad)(void *ctx, uint16_t pad, bool high);
	const char *(*io)(void *ctx, bool on);
	void (*wait_us)(void *ctx, uint32_t us);
	void *ctx;
	struct slg slg;
	struct rt6160 converter;
	/* kept here */
	uint8_t users[LGA_CAM_RAILS];
	bool chip_open;
	uint32_t pattern;                       /* the power chip's number, as read */
	uint8_t converter_id;
};

static inline const char *
lga_cam_converter(struct lga_cam_power *p, bool on)
{
	const char *why = p->pmic_pad(p->ctx, CPM_CAM_PAD_BB, on);
	if (why == NULL && on) {
		p->wait_us(p->ctx, RT6160_READY_US);
		why = rt6160_set(&p->converter, &p->converter_id);
	}
	return why;
}

/* one supply switched, and up when this returns */
static inline const char *
lga_cam_rail_switch(struct lga_cam_power *p, enum lga_cam_rail rail, bool on)
{
	const char *why;
	switch (rail) {
	case LGA_CAM_BB:
	case LGA_CAM_BUCK:
		why = rail == LGA_CAM_BB ? lga_cam_converter(p, on) : p->pmic_pad(p->ctx, CPM_CAM_PAD_BUCK, on);
		if (why == NULL && on) {
			p->wait_us(p->ctx, LGA_CAM_CONVERTER_US);
		}
		return why;
	case LGA_CAM_IO:
		return p->io(p->ctx, on);
	case LGA_CAM_VDIG:
		return p->pmic_pad(p->ctx, CPM_CAM_PAD_VDIG, on);
	case LGA_CAM_VANA:
		return p->pmic_pad(p->ctx, CPM_CAM_PAD_VANA, on);
	case LGA_CAM_SW1:
	case LGA_CAM_SW2:
		return slg_switch(&p->slg, 1 + rail - LGA_CAM_SW1, on);
	default:
		return rail < LGA_CAM_RAILS ? slg_ldo(&p->slg, 1 + rail - LGA_CAM_LDO1, on) : "no such camera supply";
	}
}

static inline bool
lga_cam_rail_is_ldo(enum lga_cam_rail rail)
{
	return rail >= LGA_CAM_LDO1 && rail <= LGA_CAM_LDO7;
}

static inline bool
lga_cam_rails_idle(const struct lga_cam_power *p)
{
	for (unsigned i = 0; i < LGA_CAM_RAILS; i++) {
		if (p->users[i] != 0) {
			return false;
		}
	}
	return true;
}

static inline const char *
lga_cam_chip(struct lga_cam_power *p, bool open)
{
	const char *why = p->pmic_pad(p->ctx, CPM_CAM_PAD_SLG, open);
	if (why == NULL && open) {
		p->wait_us(p->ctx, LGA_CAM_CHIP_US);
		why = slg_open(&p->slg, &p->pattern);
		if (why != NULL) {
			p->pmic_pad(p->ctx, CPM_CAM_PAD_SLG, false);
		}
	}
	p->chip_open = open && why == NULL;
	return why;
}

/*
 * NULL when done, *switched whether the supply itself changed (its delay is then due). A supply that would not come up
 * has no user more, and is switched off again.
 */
static inline const char *
lga_cam_rail(struct lga_cam_power *p, enum lga_cam_rail rail, bool on, bool *switched)
{
	const char *why = NULL;
	*switched = false;
	if ((unsigned)rail >= LGA_CAM_RAILS || (!on && p->users[rail] == 0)) {
		return "no such camera supply, or one nobody uses";
	}
	if (on && !p->chip_open && (why = lga_cam_chip(p, true)) != NULL) {
		return why;
	}
	if (on ? p->users[rail]++ == 0 : --p->users[rail] == 0) {
		*switched = true;
		why = lga_cam_rail_switch(p, rail, on);
		if (why != NULL && on) {
			p->users[rail] = 0;
			(void)lga_cam_rail_switch(p, rail, false);
		}
	}
	if (p->chip_open && lga_cam_rails_idle(p)) {
		const char *closed = lga_cam_chip(p, false);
		why = why != NULL ? why : closed;
	}
	return why;
}

/* all of it off, the way it went on turned round; the first complaint is returned, and none of them stops it */
static inline const char *
lga_cam_rails_off(struct lga_cam_power *p)
{
	const char *first = NULL, *why;
	for (int i = LGA_CAM_RAILS - 1; i >= 0; i--) {
		if (p->users[i] != 0) {
			p->users[i] = 0;
			why = lga_cam_rail_switch(p, (enum lga_cam_rail)i, false);
			first = first != NULL ? first : why;
		}
	}
	if (p->chip_open) {
		why = lga_cam_chip(p, false);
		first = first != NULL ? first : why;
	}
	return first;
}

#endif /* _HAKIOS_LGA_CAM_RAILS_H_ */
