/* SPDX-License-Identifier: MIT-0 */
/*
 * Host test of the Pixel 10 panel driver's arithmetic (drivers/display/panel/lga/hakios.lga_panel.h and the table it reads,
 * hakios.gs_panels.h): the table against itself, the revision decode against Google's stage codes, the DBV of every level
 * for every panel and revision inside the panel's normal range and never in high brightness mode, the bytes of DCS 0x51
 * against the 0x51 commands Google's own drivers send, and the DSI host's command-interface words. Run by
 * tools/lga-panel-test.sh. It says nothing about the hardware.
 */
#include <stdio.h>
#include <string.h>
#include "../drivers/display/panel/lga/hakios.lga_panel.h"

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

int
main(void)
{
	table();
	revisions();
	levels();
	commands();
	printf("lga_panel_test: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
