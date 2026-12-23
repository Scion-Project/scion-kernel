/* SPDX-License-Identifier: MIT-0 */
/*
 * A camera's link into the Pixel 10's front end, brought up and down: one host and its PHYs (hakios.lga_cam_phy.h). Done
 * while the sensor has power, its settings and its clock, but does not stream: the PHYs learn the lanes' rest state then.
 *
 *   lga_cam_link_up()       NULL when the PHYs run
 *   lga_cam_link_rests()    true when every lane is seen at rest, which says that this is the right link and that the
 *                           sensor drives it. Which link number a camera is on is inferred, not read, so this is the check
 *   lga_cam_link_down()     after the sensor has stopped
 *
 * Plain C, tested as hakios.lga_fe.h says. Sources as there; that the letters of the CSI ports count the links is
 * inferred by the reader. Not run on a phone.
 */
#ifndef _HAKIOS_LGA_CAM_LINK_H_
#define _HAKIOS_LGA_CAM_LINK_H_

#include "hakios.lga_cam_phy.h"
#include "hakios.lga_fe.h"

#define LGA_CAM_LINK_MAIN       1               /* port B, C-PHY */
#define LGA_CAM_LINK_WIDE       4               /* port E, D-PHY */
#define LGA_CAM_LINK_SHARED     6               /* port F, D-PHY: the front or the telephoto, by a switch on the board */

struct lga_cam_link_part {
	uint8_t number;                         /* what a stream is given (hakios.lga_fe_stream.h) */
	bool cphy;
	uint8_t host;                           /* LGA_FE_HOST() */
	uint8_t phys;
	struct { uint8_t control; uint32_t add; uint16_t rest; } phy[2];        /* LGA_FE_PHY_CONTROL(); to the table's offsets */
};

#define LGA_HOST_ON             0x00cu
#define LGA_HOST_RESET          0x010u          /* 3: released */
#define LGA_HOST_STREAM(n)      (0x800u + 4 * (n))      /* data type, virtual channel << 8, data type << 16 */
#define LGA_HOST_LANES          0x818u
#define LGA_PHY_STATE           0x8u            /* from its control: bit 0 ready; the lanes at rest */
#define LGA_PHY_READY_MS        400u

static inline const struct lga_cam_link_part *
lga_cam_link_part(unsigned number)
{
	static const struct lga_cam_link_part links[] = {
		{ LGA_CAM_LINK_MAIN, true, 1, 1, { { 1, 0, 0x10 }, { 0, 0, 0 } } },
		{ LGA_CAM_LINK_WIDE, false, 4, 2, { { 4, 0, 0x130 }, { 5, 0x20000, 0x30 } } },
		{ LGA_CAM_LINK_SHARED, false, 6, 2, { { 6, 0x40000, 0x130 }, { 7, 0x60000, 0x30 } } },
	};
	for (unsigned i = 0; i < sizeof(links) / sizeof(links[0]); i++) {
		if (links[i].number == number) {
			return &links[i];
		}
	}
	return NULL;
}

static inline void
lga_phy_list(struct lga_fe *fe, const struct lga_phy_set *s, size_t n, uint32_t add, bool fast)
{
	for (; n > 0; n--, s++) {
		lga_fe_put(fe, LGA_FE_LINKS + s->at + add, fast ? s->fast : s->slow);
	}
}

static inline void
lga_dphy_set(struct lga_fe *fe, uint32_t add, bool second, uint32_t mbps)
{
	const bool fast = mbps > LGA_DPHY_FAST_MBPS;
	for (size_t i = 0; i < sizeof(lga_dphy_first) / sizeof(lga_dphy_first[0]); i++) {
		struct lga_phy_set s = lga_dphy_first[i];
		if (s.at == LGA_DPHY_RATE_AT) {
			s.slow = s.fast = lga_dphy_rate(mbps);
		} else if (second && s.at == LGA_DPHY_SECOND_AT) {
			s.slow = LGA_DPHY_SECOND_SLOW;
			s.fast = LGA_DPHY_SECOND_FAST;
		}
		lga_phy_list(fe, &s, 1, add, fast);
	}
	for (unsigned n = 0; n < 2 * LGA_DPHY_SKEWS; n++) {
		lga_fe_put(fe, LGA_FE_LINKS + LGA_DPHY_SKEW_AT + add, lga_dphy_skew(n % LGA_DPHY_SKEWS));
	}
	lga_phy_list(fe, lga_dphy_last, sizeof(lga_dphy_last) / sizeof(lga_dphy_last[0]), add, fast);
}

static inline void
lga_cam_link_down(struct lga_fe *fe, const struct lga_cam_link_part *l)
{
	for (unsigned i = 0; i < l->phys; i++) {
		const uint32_t control = LGA_FE_PHY_CONTROL(l->phy[i].control);
		lga_fe_put(fe, control, fe->rd(fe->ctx, control) & ~3u);
	}
	lga_fe_put(fe, LGA_FE_HOST(l->host) + LGA_HOST_ON, 0);
	lga_fe_put(fe, LGA_FE_HOST(l->host) + LGA_HOST_RESET, 0);
}

/* rate: Mb/s a lane for a D-PHY, Msym/s a trio for a C-PHY; takes raw 10 of virtual channel 0 to the stream */
static inline const char *
lga_cam_link_up(struct lga_fe *fe, const struct lga_cam_link_part *l, uint32_t rate, unsigned stream, uint8_t data_type)
{
	const uint32_t h = LGA_FE_HOST(l->host);
	if (stream > 5 || (l->cphy ? rate != LGA_CPHY_MSPS : lga_dphy_rate(rate) == 0)) {
		return "no settings are known for a camera link at that rate";
	}
	lga_fe_put(fe, h + LGA_HOST_ON, 0);
	lga_fe_put(fe, h + LGA_HOST_RESET, 0);
	lga_fe_put(fe, h + LGA_HOST_ON, 1);
	lga_fe_put(fe, h + LGA_HOST_RESET, 3);
	(void)fe->rd(fe->ctx, h);
	lga_fe_put(fe, h + 0x024, 0);
	lga_fe_put(fe, h + 0x100, l->cphy);
	lga_fe_put(fe, h + 0x104, 8);
	lga_fe_put(fe, h + 0x200, 0);
	lga_fe_put(fe, h + 0x204, 0);
	if (!l->cphy) {
		lga_fe_put(fe, h + 0x400, 1);
		lga_fe_put(fe, h + 0x404, 0x100000);
	}
	for (unsigned i = 0; i < l->phys; i++) {
		const uint32_t control = LGA_FE_PHY_CONTROL(l->phy[i].control);
		const uint32_t held = l->cphy ? 0x72a700 : i == 0 ? 0x70a700 : 0x70a600;
		lga_fe_put(fe, control, held);
		if (l->cphy) {
			lga_phy_list(fe, lga_cphy, sizeof(lga_cphy) / sizeof(lga_cphy[0]), l->phy[i].add, false);
		} else {
			lga_dphy_set(fe, l->phy[i].add, i == 1, rate);
		}
		lga_fe_put(fe, control, held | 3);
		if (!lga_fe_becomes(fe, control + LGA_PHY_STATE, 1, 1, LGA_PHY_READY_MS)) {
			lga_cam_link_down(fe, l);
			return "a PHY of the camera's link did not get ready";
		}
		lga_fe_put(fe, control, (held & 0xffff) | (l->cphy ? 0x20000 : 0) | 3);         /* no lane forced to receive */
	}
	lga_fe_put(fe, h + LGA_HOST_ON, 1);
	lga_fe_put(fe, h + LGA_HOST_STREAM(stream), data_type | (uint32_t)data_type << 16);
	lga_fe_put(fe, h + LGA_HOST_LANES, l->cphy ? 0x101 : 0x10101);
	return NULL;
}

/* each PHY's own word in *state, for the log */
static inline bool
lga_cam_link_rests(struct lga_fe *fe, const struct lga_cam_link_part *l, uint32_t state[2])
{
	bool all = true;
	state[1] = 0;
	for (unsigned i = 0; i < l->phys; i++) {
		state[i] = fe->rd(fe->ctx, LGA_FE_PHY_CONTROL(l->phy[i].control) + LGA_PHY_STATE);
		all = all && (state[i] & l->phy[i].rest) == l->phy[i].rest;
	}
	return all;
}

#endif /* _HAKIOS_LGA_CAM_LINK_H_ */
