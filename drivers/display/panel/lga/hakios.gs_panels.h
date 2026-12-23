/* SPDX-License-Identifier: MIT */
/*
 * Copyright 2023 Google LLC
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
 * documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
 * rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
 * persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
 * WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
 * COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
 * OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */
/*
 * The Pixel 10's (frankel's) two panels as Google's own drivers describe them: their mode, DSC slices, DSI clock and
 * brightness ranges. Values transcribed from Google's MIT-licensed panel drivers (each file's first line is
 * "SPDX-License-Identifier: MIT"; the notice above is common/LICENSE of the same tree), at
 * github.com/azagramac/pixel10-kernel-aosp 6f689be7fa23 (a public copy of Google's kernel for the Pixel 10 family):
 *
 *   private/google-modules/display/panels/muzel/panel-gs-flea.c   ("google,gs-flea", MODULE_AUTHOR Safayat Ullah)
 *   private/google-modules/display/panels/muzel/panel-gs-fleb.c   ("google,gs-fleb", MODULE_AUTHOR Cathy Hsu)
 *   private/google-modules/display/common/gs_panel/gs_panel_funcs_defaults.c   (gs_panel_get_panel_rev: the build code)
 *   private/google-modules/display/common/gs_panel/gs_panel.c      (ext_info_regs: 0xDA 0xDB 0xDC 0xA1)
 *
 * and, from the same two panel drivers, the commands a panel is told its refresh rate with (flea_change_frequency(),
 * fleb_change_frequency()) and is put to sleep and woken with (flea_off_cmds, fleb_off_cmds, the two init lists' first
 * command and the enable functions' last).
 *
 * Which of the two a frankel carries is in its device tree (lga-frankel-display.dtsi lists both, with DSI at 756 Mbps:
 * "google,gs-flea" and "google,gs-fleb"), chosen by the boot loader; which a given phone has is read from the panel
 * (hakios.lga_panel.h: lga_panel_kind_of_pps).
 * The struct and its layout are Scion's; the numbers are Google's. Plain C, no kernel header (tools/arch-layers.conf: a
 * codec, exercised by tools/lga_panel_test.c).
 */
#ifndef HAKIOS_GS_PANELS_H
#define HAKIOS_GS_PANELS_H

#include <stdint.h>

/* gs_panel_funcs_defaults.c gs_panel_get_panel_rev(): the revision number made from the build code (DCS 0xDB) as
 * flea_get_panel_rev()/fleb_get_panel_rev() make it, (code & 0xE0) >> 3 | (code & 0x0C) >> 2, and what it names */
#define GS_REV_PROTO1           0x00
#define GS_REV_PROTO1_1         0x01
#define GS_REV_PROTO1_2         0x02
#define GS_REV_EVT1             0x08
#define GS_REV_EVT1_1           0x09
#define GS_REV_EVT1_2           0x0A
#define GS_REV_DVT1             0x0C
#define GS_REV_DVT1_1           0x0D
#define GS_REV_PVT              0x10
#define GS_REV_MP               0x14
#define GS_REV_UNKNOWN          0xFF    /* any other value: Google's driver takes it as the latest revision */

/* the DCS registers Google's driver reads the panel's identity from (gs_panel.c ext_info_regs), and the brightness */
#define GS_DCS_GET_POWER_MODE   0x0A    /* bit 4 sleep out, bit 2 display on */
#define GS_DCS_EXTINFO_0        0xDA
#define GS_DCS_EXTINFO_1        0xDB    /* the build code */
#define GS_DCS_EXTINFO_2        0xDC
#define GS_DCS_SET_BRIGHTNESS   0x51    /* two bytes, the level's high byte first (swab16 then little-endian) */
#define GS_DCS_GET_BRIGHTNESS   0x52
#define GS_DCS_GET_PPS          0xA2    /* how the picture it takes is compressed: the DSC picture parameter set */

struct gs_panel_brightness {
	uint16_t dbv_min, dbv_max;      /* the normal range (the panel's "level"), DBV */
	uint16_t hbm_min, hbm_max;      /* high brightness mode, DBV: never used by Scion's driver */
	uint16_t nits_min, nits_max;    /* the normal range in nits */
	uint16_t hbm_nits_max;
	uint16_t dbv_140_nits;          /* default_brightness, "dbv_for_140_nits" */
};

/* one DCS command of a sequence: its bytes (the first is the command), and how long to wait after it */
#define GS_PANEL_CMD_BYTES      3
#define GS_PANEL_SEQ_CMDS       4
struct gs_panel_cmd {
	uint8_t len;
	uint8_t bytes[GS_PANEL_CMD_BYTES];
	uint16_t wait_ms;
};
struct gs_panel_seq {
	uint8_t count;
	struct gs_panel_cmd cmd[GS_PANEL_SEQ_CMDS];
};

#define GS_REV_NONE             0xFE    /* no revision (hz_more_rev: every revision's rate is set by hz_60/hz_120 alone) */

struct gs_panel_fact {
	const char *name;               /* the device tree's label */
	const char *compatible;
	uint16_t hdisplay, vdisplay;
	uint16_t hfp, hsa, hbp, vfp, vsa, vbp;
	uint16_t width_mm, height_mm;
	uint16_t te_usec_60, te_usec_120;       /* the TE pulse's width in the 60 Hz and 120 Hz modes */
	uint16_t dsc_slice_width, dsc_slice_height, dsc_count;
	uint16_t dsc_bpp_x16;           /* bits_per_pixel as drm_dsc_config holds it: 128 = 8.0 bpp */
	uint16_t dsi_mbps, dsi_mbps_alt;        /* MIPI_DSI_FREQ_DEFAULT and _ALTERNATIVE */
	uint8_t lanes;
	struct gs_panel_brightness late;        /* the first configuration: Google's driver takes it for MP phones */
	struct gs_panel_brightness early;       /* the prototypes' (flea: below EVT1; fleb: PROTO1 and PROTO1.1 only) */
	struct gs_panel_seq hz_60, hz_120;      /* the panel told its refresh rate */
	uint8_t hz_more_rev;            /* the revision Google's driver sends more to with a rate (a long table of its own):
	                                 * a rate is not set on it here. GS_REV_NONE: no such revision */
	struct gs_panel_seq off, on;            /* display off and sleep in; sleep out and display on */
};

#define GS_PANEL_FLEA   0
#define GS_PANEL_FLEB   1
#define GS_PANEL_COUNT  2

static const struct gs_panel_fact gs_panels[GS_PANEL_COUNT] = {
	[GS_PANEL_FLEA] = {
		/* panel-gs-flea.c: HDISPLAY/VDISPLAY, HFP/HSA/HBP, VFP/VSA/VBP, WIDTH_MM/HEIGHT_MM, flea_modes, pps_config,
		 * MIPI_DSI_FREQ_DEFAULT/ALTERNATIVE, google_flea.data_lane_cnt, flea_brt_configs (EVT1+ first, then < EVT1) */
		.name = "google-flea", .compatible = "google,gs-flea",
		.hdisplay = 1080, .vdisplay = 2424,
		.hfp = 32, .hsa = 12, .hbp = 16, .vfp = 8, .vsa = 2, .vbp = 16,
		.width_mm = 65, .height_mm = 146,
		.te_usec_60 = 8606, .te_usec_120 = 276,
		.dsc_slice_width = 540, .dsc_slice_height = 101, .dsc_count = 2, .dsc_bpp_x16 = 128,
		.dsi_mbps = 756, .dsi_mbps_alt = 740, .lanes = 4,
		.late = { .dbv_min = 128, .dbv_max = 3499, .hbm_min = 3500, .hbm_max = 4095,
		          .nits_min = 1, .nits_max = 1400, .hbm_nits_max = 2000, .dbv_140_nits = 1225 },
		.early = { .dbv_min = 184, .dbv_max = 3427, .hbm_min = 3428, .hbm_max = 4095,
		           .nits_min = 2, .nits_max = 1200, .hbm_nits_max = 1800, .dbv_140_nits = 1290 },
		/* flea_change_frequency(): test_key_enable, 0x83 with 0x08 for 60 Hz and 0x00 for 120, panel_update,
		 * test_key_disable */
		.hz_60 = { 4, { { 3, { 0xF0, 0x5A, 0x5A }, 0 }, { 2, { 0x83, 0x08 }, 0 }, { 2, { 0xF7, 0x2F }, 0 }, { 3, { 0xF0, 0xA5, 0xA5 }, 0 } } },
		.hz_120 = { 4, { { 3, { 0xF0, 0x5A, 0x5A }, 0 }, { 2, { 0x83, 0x00 }, 0 }, { 2, { 0xF7, 0x2F }, 0 }, { 3, { 0xF0, 0xA5, 0xA5 }, 0 } } },
		.hz_more_rev = GS_REV_NONE,
		/* flea_off_cmds: display off, then sleep in and 120 ms; flea_init_cmds' first: sleep out and 120 ms; flea_enable()'s
		 * last: display on */
		.off = { 2, { { 1, { 0x28 }, 0 }, { 1, { 0x10 }, 120 } } },
		.on = { 2, { { 1, { 0x11 }, 120 }, { 1, { 0x29 }, 0 } } },
	},
	[GS_PANEL_FLEB] = {
		/* panel-gs-fleb.c: the same names, fleb_modes, fleb_dsc_cfg, MIPI_DSI_FREQ_MBPS_DEFAULT/ALTERNATIVE, gs_fleb,
		 * fleb_brt_configs (PANEL_REV_EVT1 | PANEL_REV_LATEST first, then PROTO1 | PROTO1_1) */
		.name = "google-fleb", .compatible = "google,gs-fleb",
		.hdisplay = 1080, .vdisplay = 2424,
		.hfp = 32, .hsa = 12, .hbp = 16, .vfp = 12, .vsa = 4, .vbp = 15,
		.width_mm = 65, .height_mm = 146,
		.te_usec_60 = 8390, .te_usec_120 = 275,
		.dsc_slice_width = 540, .dsc_slice_height = 24, .dsc_count = 2, .dsc_bpp_x16 = 128,
		.dsi_mbps = 756, .dsi_mbps_alt = 740, .lanes = 4,
		.late = { .dbv_min = 1, .dbv_max = 3826, .hbm_min = 3827, .hbm_max = 4095,
		          .nits_min = 1, .nits_max = 1400, .hbm_nits_max = 2000, .dbv_140_nits = 1870 },
		.early = { .dbv_min = 1, .dbv_max = 3628, .hbm_min = 3629, .hbm_max = 3939,
		           .nits_min = 2, .nits_max = 1200, .hbm_nits_max = 1800, .dbv_140_nits = 1816 },
		/* fleb_change_frequency(): 0x2F with 0x02 for 60 Hz and 0x00 for 120, then an empty command "for flush"; at
		 * PANEL_REVID_EVT1_1 a 71-byte 0xA9 goes between the two, which is not sent from here */
		.hz_60 = { 2, { { 2, { 0x2F, 0x02 }, 0 }, { 1, { 0x00 }, 0 } } },
		.hz_120 = { 2, { { 2, { 0x2F, 0x00 }, 0 }, { 1, { 0x00 }, 0 } } },
		.hz_more_rev = GS_REV_EVT1_1,
		/* fleb_off_cmds: display off and 100 ms, sleep in and 120 ms; fleb_init_cmds' sleep out and 120 ms; fleb_enable()'s
		 * last: display on */
		.off = { 2, { { 1, { 0x28 }, 100 }, { 1, { 0x10 }, 120 } } },
		.on = { 2, { { 1, { 0x11 }, 120 }, { 1, { 0x29 }, 0 } } },
	},
};

#endif /* HAKIOS_GS_PANELS_H */
