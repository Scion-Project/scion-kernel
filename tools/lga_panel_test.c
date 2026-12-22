/* SPDX-License-Identifier: MIT-0 */
/*
 * Host test of the Pixel 10 panel driver's arithmetic (drivers/display/panel/lga/hakios.lga_panel.h and the table it reads,
 * hakios.gs_panels.h): the table against itself, the revision decode against Google's stage codes, the DBV of every level
 * for every panel and revision inside the panel's normal range and never in high brightness mode, the bytes of DCS 0x51
 * against the 0x51 commands Google's own drivers send, the DSI host's command-interface words, and the refresh-rate and
 * sleep sequences: their bytes against the ones Google's drivers send, every command of every sequence on the list of
 * commands that may be sent and nothing else on it, and each as the DSI packet it goes out as. Run by
 * tools/lga-panel-test.sh, which also runs it against copies of the headers with one mistake in each. It says nothing
 * about the hardware.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.lga_panel.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static void
table(void)
{
	for (int k = 0; k < GS_PANEL_COUNT; k++) {
		const struct gs_panel_fact *p = &gs_panels[k];
		const struct gs_panel_brightness *b[2] = { &p->late, &p->early };

		CHECK(p->hdisplay == 1080 && p->vdisplay == 2424);
		CHECK(p->dsc_count * p->dsc_slice_width == p->hdisplay);        /* two slices make a line */
		CHECK(p->vdisplay % p->dsc_slice_height == 0);                  /* whole slices make the picture */
		CHECK(p->dsc_bpp_x16 == 128 && p->lanes == 4 && p->dsi_mbps == 756 && p->dsi_mbps_alt == 740);
		CHECK(p->te_usec_120 < p->te_usec_60);
		for (int i = 0; i < 2; i++) {
			CHECK(b[i]->dbv_min < b[i]->dbv_max);
			CHECK(b[i]->hbm_min == b[i]->dbv_max + 1);              /* high brightness starts where normal ends */
			CHECK(b[i]->hbm_max <= 4095);                           /* 12-bit DBV */
			CHECK(b[i]->dbv_140_nits > b[i]->dbv_min && b[i]->dbv_140_nits < b[i]->dbv_max);
			CHECK(b[i]->nits_min < b[i]->nits_max && b[i]->nits_max < b[i]->hbm_nits_max);
		}
	}
	CHECK(strcmp(gs_panels[GS_PANEL_FLEA].compatible, "google,gs-flea") == 0);
	CHECK(strcmp(gs_panels[GS_PANEL_FLEB].compatible, "google,gs-fleb") == 0);
}

static void
revisions(void)
{
	/* build code (DCS 0xDB) high nibble = stage as gs_panel_get_panel_rev_full() names them: 0 proto, 4 EVT, 6 DVT,
	 * 8 PVT, A MP; bits 3:2 the minor */
	CHECK(lga_panel_rev(0x00) == GS_REV_PROTO1);
	CHECK(lga_panel_rev(0x04) == GS_REV_PROTO1_1);
	CHECK(lga_panel_rev(0x08) == GS_REV_PROTO1_2);
	CHECK(lga_panel_rev(0x40) == GS_REV_EVT1);
	CHECK(lga_panel_rev(0x44) == GS_REV_EVT1_1);
	CHECK(lga_panel_rev(0x48) == GS_REV_EVT1_2);
	CHECK(lga_panel_rev(0x60) == GS_REV_DVT1);
	CHECK(lga_panel_rev(0x64) == GS_REV_DVT1_1);
	CHECK(lga_panel_rev(0x80) == GS_REV_PVT);
	CHECK(lga_panel_rev(0xA0) == GS_REV_MP);
	CHECK(lga_panel_rev(0xA3) == GS_REV_MP);                /* bits 1:0, the variant, do not count */
	CHECK(lga_panel_rev(0xE0) == GS_REV_UNKNOWN);
	CHECK(lga_panel_rev(0x20) == GS_REV_UNKNOWN);
	for (int c = 0; c < 256; c++) {
		CHECK(strlen(lga_panel_rev_name(lga_panel_rev((uint8_t)c))) > 0);
	}
	/* which brightness table: the MP phone's is the first of each panel's list */
	CHECK(lga_panel_brightness_of(GS_PANEL_FLEA, GS_REV_MP) == &gs_panels[GS_PANEL_FLEA].late);
	CHECK(lga_panel_brightness_of(GS_PANEL_FLEB, GS_REV_MP) == &gs_panels[GS_PANEL_FLEB].late);
	CHECK(lga_panel_brightness_of(GS_PANEL_FLEA, GS_REV_UNKNOWN) == &gs_panels[GS_PANEL_FLEA].late);
	CHECK(lga_panel_brightness_of(GS_PANEL_FLEA, GS_REV_PROTO1_2) == &gs_panels[GS_PANEL_FLEA].early);
	CHECK(lga_panel_brightness_of(GS_PANEL_FLEB, GS_REV_PROTO1_2) == &gs_panels[GS_PANEL_FLEB].late);
	CHECK(lga_panel_brightness_of(GS_PANEL_FLEB, GS_REV_PROTO1_1) == &gs_panels[GS_PANEL_FLEB].early);
	CHECK(lga_panel_brightness_of(LGA_PANEL_EITHER, GS_REV_MP) == 0);
	CHECK(lga_panel_brightness_of(7, GS_REV_MP) == 0);
}

static void
levels(void)
{
	static const uint8_t revs[] = { GS_REV_PROTO1, GS_REV_PROTO1_1, GS_REV_PROTO1_2, GS_REV_EVT1, GS_REV_EVT1_1,
	    GS_REV_EVT1_2, GS_REV_DVT1, GS_REV_DVT1_1, GS_REV_PVT, GS_REV_MP, GS_REV_UNKNOWN };
	uint16_t lo, hi;

	lga_panel_range(LGA_PANEL_EITHER, GS_REV_MP, &lo, &hi);
	CHECK(lo == 184 && hi == 3427);         /* inside every row of both tables */
	lga_panel_range(GS_PANEL_FLEA, GS_REV_MP, &lo, &hi);
	CHECK(lo == 128 && hi == 3499);
	lga_panel_range(GS_PANEL_FLEB, GS_REV_MP, &lo, &hi);
	CHECK(lo == 1 && hi == 3826);
	for (int k = -1; k < GS_PANEL_COUNT; k++) {
		for (unsigned r = 0; r < sizeof(revs); r++) {
			uint16_t prev = 0;
			lga_panel_range(k, revs[r], &lo, &hi);
			CHECK(lga_panel_dbv(k, revs[r], -5) == lo && lga_panel_dbv(k, revs[r], 0) == lo);
			CHECK(lga_panel_dbv(k, revs[r], 255) == hi && lga_panel_dbv(k, revs[r], 1000) == hi);
			for (int l = 0; l <= 255; l++) {
				uint16_t d = lga_panel_dbv(k, revs[r], l);
				CHECK(d >= lo && d <= hi);
				CHECK(d >= prev);                       /* never darker for a higher level */
				prev = d;
				for (int p = 0; p < GS_PANEL_COUNT; p++) {      /* never high brightness mode, whichever it is */
					const struct gs_panel_brightness *b = lga_panel_brightness_of(p, revs[r]);
					if (k == p || k == LGA_PANEL_EITHER) {
						CHECK(d < b->hbm_min);
					}
				}
			}
		}
	}
	CHECK(lga_panel_level_of_nits(GS_PANEL_FLEA, GS_REV_MP, 0) == 0);
	CHECK(lga_panel_level_of_nits(GS_PANEL_FLEA, GS_REV_MP, 1400) == 255);
	CHECK(lga_panel_level_of_nits(GS_PANEL_FLEA, GS_REV_MP, 5000) == 255);
	CHECK(lga_panel_level_of_nits(GS_PANEL_FLEA, GS_REV_MP, 700) == 127);
	CHECK(lga_panel_level_of_nits(LGA_PANEL_EITHER, GS_REV_MP, 1200) == 255);
}

static void
commands(void)
{
	uint8_t c[3], r[2];
	uint32_t w[2];

	/* the 0x51 commands Google's drivers send whole: flea's AOD "low" (0x51 0x01 0x6D) and "high" (0x02 0xF5), and fleb's
	 * 0x51 0x0E 0xF2 in its init list, which is fleb's normal-range top, 3826 */
	lga_panel_brightness_cmd(0x016D, c);
	CHECK(c[0] == 0x51 && c[1] == 0x01 && c[2] == 0x6D);
	lga_panel_brightness_cmd(0x02F5, c);
	CHECK(c[0] == 0x51 && c[1] == 0x02 && c[2] == 0xF5);
	lga_panel_brightness_cmd(gs_panels[GS_PANEL_FLEB].late.dbv_max, c);
	CHECK(c[0] == 0x51 && c[1] == 0x0E && c[2] == 0xF2);
	r[0] = 0x04; r[1] = 0xC9;
	CHECK(lga_panel_dbv_of_reply(r) == 1225);
	for (uint32_t d = 0; d < 4096; d++) {
		lga_panel_brightness_cmd((uint16_t)d, c);
		CHECK(lga_panel_dbv_of_reply(&c[1]) == d);
	}

	/* the command interface's words */
	lga_panel_brightness_cmd(1225, c);
	CHECK(lga_cri_words(c, 3, w, 2) == 1 && w[0] == 0x00C90451);
	CHECK(lga_cri_words(c, 3, w, 0) == -1);
	{
		const uint8_t five[5] = { 1, 2, 3, 4, 5 };
		CHECK(lga_cri_words(five, 5, w, 2) == 2 && w[0] == 0x04030201 && w[1] == 0x00000005);
	}
	CHECK(lga_cri_long(DSI_DT_DCS_LONG_WRITE, 3, 1) == 0x21000339);
	CHECK(lga_cri_long(DSI_DT_DCS_LONG_WRITE, 3, 0) == 0x20000339);
	CHECK(lga_cri_short(DSI_DT_SET_MAX_RETURN, 2, 0, 1) == 0x01000237);
	CHECK(lga_cri_short(DSI_DT_DCS_SHORT_WRITE_1, 0x9D, 0x01, 0) == 0x00019D15);       /* "DSC enable" as Google sends it */
	CHECK(lga_cri_read(0x52, 1) == 0x11005206);
	CHECK(lga_cri_read(0x0A, 0) == 0x10000A06);
	CHECK(lga_cri_reply_is_data(0x00009C21) && !lga_cri_reply_is_long(0x00009C21));
	CHECK(lga_cri_reply_is_data(0x00C90422));
	CHECK(lga_cri_reply_is_data(0x0000021C) && lga_cri_reply_is_long(0x0000021C));
	CHECK(!lga_cri_reply_is_data(0x00000002));                                         /* acknowledge and error report */
}

static bool
cmd_is(const struct gs_panel_cmd *c, uint8_t len, uint8_t b0, uint8_t b1, uint8_t b2, uint16_t wait_ms)
{
	return c->len == len && c->bytes[0] == b0 && (len < 2 || c->bytes[1] == b1) && (len < 3 || c->bytes[2] == b2) &&
	       c->wait_ms == wait_ms;
}

static void
rates(void)
{
	const struct gs_panel_seq *q;
	const uint8_t revs[] = { GS_REV_PROTO1, GS_REV_PROTO1_1, GS_REV_EVT1, GS_REV_EVT1_1, GS_REV_EVT1_2, GS_REV_DVT1, GS_REV_PVT,
		                 GS_REV_MP, GS_REV_UNKNOWN };

	/* flea, as flea_change_frequency() sends them: the test key on, 0x83 with the rate, the update, the test key off */
	q = lga_panel_hz_seq(GS_PANEL_FLEA, GS_REV_MP, 60);
	CHECK(q != 0 && q->count == 4);
	CHECK(q != 0 && cmd_is(&q->cmd[0], 3, 0xF0, 0x5A, 0x5A, 0) && cmd_is(&q->cmd[1], 2, 0x83, 0x08, 0, 0) &&
	    cmd_is(&q->cmd[2], 2, 0xF7, 0x2F, 0, 0) && cmd_is(&q->cmd[3], 3, 0xF0, 0xA5, 0xA5, 0));
	q = lga_panel_hz_seq(GS_PANEL_FLEA, GS_REV_MP, 120);
	CHECK(q != 0 && q->count == 4);
	CHECK(q != 0 && cmd_is(&q->cmd[0], 3, 0xF0, 0x5A, 0x5A, 0) && cmd_is(&q->cmd[1], 2, 0x83, 0x00, 0, 0) &&
	    cmd_is(&q->cmd[2], 2, 0xF7, 0x2F, 0, 0) && cmd_is(&q->cmd[3], 3, 0xF0, 0xA5, 0xA5, 0));

	/* fleb, as fleb_change_frequency() sends them: 0x2F with the rate, then the empty command */
	q = lga_panel_hz_seq(GS_PANEL_FLEB, GS_REV_MP, 60);
	CHECK(q != 0 && q->count == 2 && cmd_is(&q->cmd[0], 2, 0x2F, 0x02, 0, 0) && cmd_is(&q->cmd[1], 1, 0x00, 0, 0, 0));
	q = lga_panel_hz_seq(GS_PANEL_FLEB, GS_REV_MP, 120);
	CHECK(q != 0 && q->count == 2 && cmd_is(&q->cmd[0], 2, 0x2F, 0x00, 0, 0) && cmd_is(&q->cmd[1], 1, 0x00, 0, 0, 0));

	/* the revision of fleb Google's driver sends a long table to with a rate gets no rate from here, and neither does a
	 * fleb whose revision could not be read (it might be that one); every other revision of fleb does, and every flea */
	for (unsigned i = 0; i < sizeof(revs); i++) {
		bool more = revs[i] == GS_REV_EVT1_1 || revs[i] == GS_REV_UNKNOWN;

		CHECK((lga_panel_hz_seq(GS_PANEL_FLEB, revs[i], 60) != 0) == !more);
		CHECK((lga_panel_hz_seq(GS_PANEL_FLEB, revs[i], 120) != 0) == !more);
		CHECK(lga_panel_hz_seq(GS_PANEL_FLEA, revs[i], 60) != 0 && lga_panel_hz_seq(GS_PANEL_FLEA, revs[i], 120) != 0);
	}
	CHECK(gs_panels[GS_PANEL_FLEA].hz_more_rev == GS_REV_NONE && gs_panels[GS_PANEL_FLEB].hz_more_rev == GS_REV_EVT1_1);
	CHECK(lga_panel_rev(0x44) == GS_REV_EVT1_1 && GS_REV_NONE != GS_REV_UNKNOWN);
	for (int c = 0; c < 256; c++) {
		CHECK(lga_panel_rev((uint8_t)c) != GS_REV_NONE);        /* no build code decodes to "no revision" */
	}

	/* no rate for a panel that is not known (the two panels' commands are not each other's), and none but 60 and 120 */
	CHECK(lga_panel_hz_seq(LGA_PANEL_EITHER, GS_REV_MP, 60) == 0 && lga_panel_hz_seq(GS_PANEL_COUNT, GS_REV_MP, 120) == 0);
	CHECK(lga_panel_hz_seq(-7, GS_REV_MP, 60) == 0);
	for (uint32_t hz = 0; hz <= 240; hz++) {
		CHECK((lga_panel_hz_seq(GS_PANEL_FLEA, GS_REV_MP, hz) != 0) == (hz == 60 || hz == 120));
		CHECK((lga_panel_hz_seq(GS_PANEL_FLEB, GS_REV_MP, hz) != 0) == (hz == 60 || hz == 120));
	}

	/* which panel, by the parameters its frames are compressed with: 2424 lines of 1080 in slices of 540 by 101 or 24 */
	{
		uint8_t pps[LGA_PANEL_PPS_BYTES] = { 0x12, 0, 0, 0x89, 0x30, 0x80, 0x09, 0x78, 0x04, 0x38, 0, 101, 0x02, 0x1C };

		CHECK(lga_panel_kind_of_pps(pps, sizeof(pps)) == GS_PANEL_FLEA);
		pps[11] = 24;
		CHECK(lga_panel_kind_of_pps(pps, sizeof(pps)) == GS_PANEL_FLEB);
		CHECK(lga_panel_kind_of_pps(pps, sizeof(pps) - 1) == LGA_PANEL_EITHER);
		CHECK(lga_panel_kind_of_pps(0, sizeof(pps)) == LGA_PANEL_EITHER);
		/* any other number in any of the eight bytes is neither panel */
		for (uint32_t i = 6; i < LGA_PANEL_PPS_BYTES; i++) {
			uint8_t was = pps[i];

			for (uint32_t v = 0; v < 256; v++) {
				pps[i] = (uint8_t)v;
				CHECK(v == was || (i == 11 && v == 101) || lga_panel_kind_of_pps(pps, sizeof(pps)) == LGA_PANEL_EITHER);
			}
			pps[i] = was;
		}
	}

	/* both rates fit the link: 1080 x 2424 at 8 bits a pixel compressed is 2.5 Gbit/s at 120 Hz against 3 Gbit/s */
	for (int k = 0; k < GS_PANEL_COUNT; k++) {
		CHECK(lga_panel_hz_fits(k, 60) && lga_panel_hz_fits(k, 120) && !lga_panel_hz_fits(k, 240));
	}
	CHECK(!lga_panel_hz_fits(LGA_PANEL_EITHER, 60) && !lga_panel_hz_fits(GS_PANEL_COUNT, 60));
}

static void
sleeps(void)
{
	const struct gs_panel_seq *q;

	/* flea_off_cmds and fleb_off_cmds: display off, sleep in, with each panel's waits */
	q = lga_panel_power_seq(GS_PANEL_FLEA, false);
	CHECK(q->count == 2 && cmd_is(&q->cmd[0], 1, 0x28, 0, 0, 0) && cmd_is(&q->cmd[1], 1, 0x10, 0, 0, 120));
	q = lga_panel_power_seq(GS_PANEL_FLEB, false);
	CHECK(q->count == 2 && cmd_is(&q->cmd[0], 1, 0x28, 0, 0, 100) && cmd_is(&q->cmd[1], 1, 0x10, 0, 0, 120));

	/* sleep out and its 120 ms, then display on: never display on before the panel is out of sleep */
	for (int k = 0; k < GS_PANEL_COUNT; k++) {
		q = lga_panel_power_seq(k, true);
		CHECK(q->count == 2 && cmd_is(&q->cmd[0], 1, 0x11, 0, 0, 120) && cmd_is(&q->cmd[1], 1, 0x29, 0, 0, 0));
	}

	/* a panel that is not known gets the sequence with the longer waits */
	CHECK(lga_panel_power_seq(LGA_PANEL_EITHER, false) == &gs_panels[GS_PANEL_FLEB].off);
	CHECK(lga_panel_power_seq(LGA_PANEL_EITHER, true) == &gs_panels[GS_PANEL_FLEB].on);
	CHECK(lga_panel_power_seq(GS_PANEL_COUNT, false) == &gs_panels[GS_PANEL_FLEB].off);
	CHECK(lga_panel_power_seq(-7, true) == &gs_panels[GS_PANEL_FLEB].on);
	for (int k = 0; k < GS_PANEL_COUNT; k++) {
		for (int i = 0; i < 2; i++) {
			CHECK(gs_panels[GS_PANEL_FLEB].off.cmd[i].wait_ms >= gs_panels[k].off.cmd[i].wait_ms);
			CHECK(gs_panels[GS_PANEL_FLEB].on.cmd[i].wait_ms >= gs_panels[k].on.cmd[i].wait_ms);
		}
	}
}

/* every command this driver has a reason to send, and nothing else: the list is gone through byte by byte */
static bool
wanted(const uint8_t *b, uint32_t len)
{
	const struct gs_panel_seq *q[4];

	if (len == 3 && b[0] == 0x51) {
		return true;                    /* brightness: any two bytes (the level is bounded where it is made) */
	}
	for (int k = 0; k < GS_PANEL_COUNT; k++) {
		q[0] = &gs_panels[k].hz_60;
		q[1] = &gs_panels[k].hz_120;
		q[2] = &gs_panels[k].off;
		q[3] = &gs_panels[k].on;
		for (int s = 0; s < 4; s++) {
			for (uint32_t i = 0; i < q[s]->count; i++) {
				if (q[s]->cmd[i].len == len && memcmp(q[s]->cmd[i].bytes, b, len) == 0) {
					return true;
				}
			}
		}
	}
	return false;
}

static void
allowed(void)
{
	uint8_t b[4];
	const struct gs_panel_seq *q[4];
	struct gs_panel_seq bad;
	int ok1 = 0, ok2 = 0, ok3 = 0;

	/* every sequence of every panel is whole and made of commands on the list */
	for (int k = 0; k < GS_PANEL_COUNT; k++) {
		q[0] = &gs_panels[k].hz_60;
		q[1] = &gs_panels[k].hz_120;
		q[2] = &gs_panels[k].off;
		q[3] = &gs_panels[k].on;
		for (int s = 0; s < 4; s++) {
			CHECK(lga_panel_seq_ok(q[s]));
		}
	}

	/* the list against every command of one, two and three bytes there is */
	for (uint32_t v = 0; v < 0x100; v++) {
		b[0] = (uint8_t)v;
		ok1 += lga_panel_may_send(b, 1);
		CHECK(lga_panel_may_send(b, 1) == wanted(b, 1));
	}
	for (uint32_t v = 0; v < 0x10000; v++) {
		b[0] = (uint8_t)(v >> 8);
		b[1] = (uint8_t)v;
		ok2 += lga_panel_may_send(b, 2);
		if (lga_panel_may_send(b, 2) != wanted(b, 2)) {
			CHECK(!"a two-byte command on the list that no sequence has, or off it that one has");
		}
	}
	/* three bytes: every command byte with every pair of parameters made of the bytes the list knows and their
	 * neighbours, and 0xF0 (the test key) with every pair there is */
	for (uint32_t c = 0; c < 0x100; c++) {
		static const uint8_t some[] = { 0x00, 0x01, 0x02, 0x08, 0x2F, 0x59, 0x5A, 0x5B, 0xA4, 0xA5, 0xA6, 0xF0, 0xFF };
		uint32_t pairs = c == 0xF0 ? 0x10000 : sizeof(some) * sizeof(some);

		b[0] = (uint8_t)c;
		if (b[0] == 0x51) {
			continue;
		}
		for (uint32_t v = 0; v < pairs; v++) {
			b[1] = c == 0xF0 ? (uint8_t)(v >> 8) : some[v / sizeof(some)];
			b[2] = c == 0xF0 ? (uint8_t)v : some[v % sizeof(some)];
			ok3 += lga_panel_may_send(b, 3);
			if (lga_panel_may_send(b, 3) != wanted(b, 3)) {
				CHECK(!"a three-byte command on the list that no sequence has, or off it that one has");
			}
		}
	}
	CHECK(ok1 == 5 && ok2 == 5 && ok3 == 2);
	b[0] = 0x51;
	b[1] = 0x0F;
	b[2] = 0xFF;
	b[3] = 0;
	CHECK(lga_panel_may_send(b, 3) && !lga_panel_may_send(b, 4) && !lga_panel_may_send(b, 0) && !lga_panel_may_send(0, 1));
	b[0] = 0x28;
	CHECK(!lga_panel_may_send(b, 4));

	/* a sequence with one command off the list, with none, with too many, with an empty command: not sent */
	bad = gs_panels[GS_PANEL_FLEA].hz_60;
	CHECK(lga_panel_seq_ok(&bad));
	bad.cmd[1].bytes[1] = 0x09;
	CHECK(!lga_panel_seq_ok(&bad));
	bad = gs_panels[GS_PANEL_FLEA].hz_60;
	bad.cmd[3].bytes[0] = 0xB0;
	CHECK(!lga_panel_seq_ok(&bad));
	bad = gs_panels[GS_PANEL_FLEA].hz_60;
	bad.count = 0;
	CHECK(!lga_panel_seq_ok(&bad));
	bad.count = GS_PANEL_SEQ_CMDS + 1;
	CHECK(!lga_panel_seq_ok(&bad));
	bad = gs_panels[GS_PANEL_FLEB].off;
	bad.cmd[1].len = 0;
	CHECK(!lga_panel_seq_ok(&bad));
	bad.cmd[1].len = GS_PANEL_CMD_BYTES + 1;
	CHECK(!lga_panel_seq_ok(&bad));
	CHECK(!lga_panel_seq_ok(0));
}

static void
packets(void)
{
	uint32_t hdr = 0, w[2] = { 0, 0 };
	const uint8_t off[1] = { 0x28 }, rate[2] = { 0x83, 0x08 }, key[3] = { 0xF0, 0x5A, 0x5A }, five[5] = { 1, 2, 3, 4, 5 };
	uint8_t dbv[3];

	/* one byte: a DCS short write with no parameter; two: with one; both whole in the header word, low-power */
	CHECK(lga_cri_cmd(off, 1, &hdr, w, 2) == 0 && hdr == 0x01002805);
	CHECK(lga_cri_cmd(rate, 2, &hdr, w, 2) == 0 && hdr == 0x01088315);
	CHECK(lga_cri_cmd(off, 1, &hdr, w, 0) == 0 && hdr == 0x01002805);       /* a short packet needs no payload room */
	/* three and more: a DCS long write, its length in the header and its bytes in the payload words */
	CHECK(lga_cri_cmd(key, 3, &hdr, w, 2) == 1 && hdr == 0x21000339 && w[0] == 0x005A5AF0);
	CHECK(lga_cri_cmd(five, 5, &hdr, w, 2) == 2 && hdr == 0x21000539 && w[0] == 0x04030201 && w[1] == 0x00000005);
	/* the brightness goes out as it always did */
	lga_panel_brightness_cmd(1225, dbv);
	CHECK(lga_cri_cmd(dbv, 3, &hdr, w, 2) == 1 && hdr == lga_cri_long(DSI_DT_DCS_LONG_WRITE, 3, 1) && w[0] == 0x00C90451);
	/* no command, an empty one, one the payload has no room for */
	CHECK(lga_cri_cmd(0, 1, &hdr, w, 2) == -1 && lga_cri_cmd(off, 0, &hdr, w, 2) == -1);
	CHECK(lga_cri_cmd(five, 5, &hdr, w, 1) == -1 && lga_cri_cmd(key, 3, &hdr, w, 0) == -1);
}

int
main(void)
{
	table();
	revisions();
	levels();
	commands();
	rates();
	sleeps();
	allowed();
	packets();
	printf("lga_panel_test: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
