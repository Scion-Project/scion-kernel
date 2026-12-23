/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10 panel driver's arithmetic, apart from the kernel so that a host test can hold it (tools/lga_panel_test.c):
 * which brightness range a panel has, a level of 0-255 as the panel's DBV, the two bytes of a DCS 0x51, the build code as
 * a revision, and the header words of the DSI host's command interface. Plain C (a codec: tools/arch-layers.conf).
 *
 * And what the display core asks of a panel (hakios.disp_core.h): its refresh rate and its sleep, as the sequences of
 * hakios.gs_panels.h picked for a panel and a revision, each command as the DSI packet it is sent as, and the list of
 * every command this driver may ever send (lga_panel_may_send): brightness, display off and on, sleep in and out, and the
 * two panels' refresh-rate commands. Nothing else: no init sequence, no high brightness mode, no power sequencing.
 *
 * The command interface (CRI) of the DSI host behind the Tensor G5's display controller, a Synopsys DesignWare DSI2 host at
 * 0x0EFD8000, as used here. Facts, and where they are from:
 *   - offsets: CORE_STATUS 0x20 (bit 16 CRI busy, bit 18 read data available), CRI_TX_HDR 0x2C0, CRI_TX_PLD 0x2C4,
 *     CRI_RX_HDR 0x2C8, CRI_RX_PLD 0x2CC; payload words little-endian, the header written last: Linux's generic DSI2 driver
 *     (drivers/gpu/drm/bridge/synopsys/dw-mipi-dsi2.c at c720af66fe0f, GPL-2.0+, read for facts, nothing copied);
 *   - the header word as Google's DSI2 host driver builds it, data type in bits 7:0, the word count (or a short packet's two
 *     bytes) in 23:8, bit 24 low-power, bit 28 a read, bit 29 a long packet; the host's address 0x0EFD8000: the Pixel 10
 *     Pro port's shim (Scion-Project/scion-blazer shim/tgl_dcs.c, MIT, Anders Madsen, used with his permission; nothing
 *     copied), which sent DCS 0x0A/0x05 reads and a 0x51 long write this way on a Pixel 10 Pro and read the level back.
 * The DBV byte order (high byte first) is Google's panel drivers' (hakios.gs_panels.h). Everything else here is ours.
 */
#ifndef HAKIOS_LGA_PANEL_H
#define HAKIOS_LGA_PANEL_H

#include <stdbool.h>
#include <stdint.h>
#include "hakios.disp_timing.h"
#include "hakios.gs_panels.h"

#define LGA_DSI0_PA             0x0EFD8000ULL   /* dsi2host@3d8000 under sswrp_dpu@ec00000 */
#define LGA_DSI_SIZE            0x800
#define LGA_DSI_CORE_ID         0x000
#define LGA_DSI_VERSION         0x004
#define LGA_DSI_MODE_STATUS     0x01C
#define LGA_DSI_CORE_STATUS     0x020
#define  LGA_DSI_CRI_BUSY       (1u << 16)
#define  LGA_DSI_CRI_RD_AVAIL   (1u << 18)
#define LGA_DSI_CRI_TX_HDR      0x2C0
#define LGA_DSI_CRI_TX_PLD      0x2C4
#define LGA_DSI_CRI_RX_HDR      0x2C8
#define LGA_DSI_CRI_RX_PLD      0x2CC
#define  LGA_HDR_LP             (1u << 24)
#define  LGA_HDR_READ           (1u << 28)
#define  LGA_HDR_LONG           (1u << 29)

/* MIPI DSI data types */
#define DSI_DT_DCS_SHORT_WRITE_0        0x05
#define DSI_DT_DCS_SHORT_WRITE_1        0x15
#define DSI_DT_DCS_READ                 0x06
#define DSI_DT_SET_MAX_RETURN           0x37
#define DSI_DT_DCS_LONG_WRITE           0x39

/* which panel: 0 flea, 1 fleb, or LGA_PANEL_EITHER when nothing says, and then only DBVs both panels take in their normal
 * range are sent */
#define LGA_PANEL_EITHER        (-1)

/*
 * Which panel answered, by the picture parameter set it takes its frames with (DCS 0xA2; VESA DSC 1.2a's layout: at
 * bytes 6 to 13 the picture's height and width and a slice's height and width, high byte first). The two panels cut the
 * same picture into slices of different heights, and a panel holding the other's would show no picture: so this says which
 * it is, and in the terms the boot loader itself had to get right. A set that is not one of the two is LGA_PANEL_EITHER.
 */
#define LGA_PANEL_PPS_BYTES     14u

static inline int
lga_panel_kind_of_pps(const uint8_t *pps, uint32_t n)
{
	if (pps == 0 || n < LGA_PANEL_PPS_BYTES) {
		return LGA_PANEL_EITHER;
	}
	for (int k = 0; k < GS_PANEL_COUNT; k++) {
		const struct gs_panel_fact *p = &gs_panels[k];
		const uint16_t want[4] = { p->vdisplay, p->hdisplay, p->dsc_slice_height, p->dsc_slice_width };
		bool same = true;

		for (uint32_t i = 0; i < 4; i++) {
			same = same && (pps[6 + 2 * i] << 8 | pps[7 + 2 * i]) == want[i];
		}
		if (same) {
			return k;
		}
	}
	return LGA_PANEL_EITHER;
}

static inline uint8_t
lga_panel_rev(uint8_t build_code)
{
	uint8_t rev = (uint8_t)(((build_code & 0xE0) >> 3) | ((build_code & 0x0C) >> 2));

	switch (rev) {
	case GS_REV_PROTO1: case GS_REV_PROTO1_1: case GS_REV_PROTO1_2: case GS_REV_EVT1: case GS_REV_EVT1_1:
	case GS_REV_EVT1_2: case GS_REV_DVT1: case GS_REV_DVT1_1: case GS_REV_PVT: case GS_REV_MP:
		return rev;
	default:
		return GS_REV_UNKNOWN;
	}
}

static inline const char *
lga_panel_rev_name(uint8_t rev)
{
	switch (rev) {
	case GS_REV_PROTO1: return "PROTO1";
	case GS_REV_PROTO1_1: return "PROTO1.1";
	case GS_REV_PROTO1_2: return "PROTO1.2";
	case GS_REV_EVT1: return "EVT1";
	case GS_REV_EVT1_1: return "EVT1.1";
	case GS_REV_EVT1_2: return "EVT1.2";
	case GS_REV_DVT1: return "DVT1";
	case GS_REV_DVT1_1: return "DVT1.1";
	case GS_REV_PVT: return "PVT";
	case GS_REV_MP: return "MP";
	default: return "unknown (taken as the latest)";
	}
}

/* the panel's brightness range for its revision, as Google's gs_panel_update_brightness_desc() picks it: the first
 * configuration whose revisions include this one, else the first. Unknown revisions are the latest, so the first. */
static inline const struct gs_panel_brightness *
lga_panel_brightness_of(int kind, uint8_t rev)
{
	const struct gs_panel_fact *p;

	if (kind < 0 || kind >= GS_PANEL_COUNT) {
		return 0;
	}
	p = &gs_panels[kind];
	if (rev == GS_REV_UNKNOWN) {
		return &p->late;
	}
	if (kind == GS_PANEL_FLEA) {
		return rev < GS_REV_EVT1 ? &p->early : &p->late;                 /* PANEL_REV_GE(EVT1), PANEL_REV_LT(EVT1) */
	}
	return (rev == GS_REV_PROTO1 || rev == GS_REV_PROTO1_1) ? &p->early : &p->late;  /* EVT1|LATEST first, PROTO1|1_1 */
}

/* the DBV range a driver may send: the panel's normal range, or, not knowing the panel, the part of the normal range every
 * panel (and revision) of the table has. High brightness mode is never entered. */
static inline void
lga_panel_range(int kind, uint8_t rev, uint16_t *lo, uint16_t *hi)
{
	const struct gs_panel_brightness *b = lga_panel_brightness_of(kind, rev);

	if (b != 0) {
		*lo = b->dbv_min;
		*hi = b->dbv_max;
		return;
	}
	*lo = 0;
	*hi = 0xFFFF;
	for (int k = 0; k < GS_PANEL_COUNT; k++) {
		const struct gs_panel_brightness *both[2] = { &gs_panels[k].late, &gs_panels[k].early };
		for (int i = 0; i < 2; i++) {
			if (both[i]->dbv_min > *lo) {
				*lo = both[i]->dbv_min;
			}
			if (both[i]->dbv_max < *hi) {
				*hi = both[i]->dbv_max;
			}
		}
	}
}

/* level 0-255 (iOS's, through hakios_panel_brightness) to a DBV: 0 is the range's bottom (the panel stays lit: Google's
 * drivers turn the pixels off for 0, which is not done here), 255 its top, linear between, rounded to nearest */
static inline uint16_t
lga_panel_dbv(int kind, uint8_t rev, int level)
{
	uint16_t lo, hi;

	lga_panel_range(kind, rev, &lo, &hi);
	if (level <= 0) {
		return lo;
	}
	if (level >= 255) {
		return hi;
	}
	return (uint16_t)(lo + ((uint32_t)(hi - lo) * (uint32_t)level + 127u) / 255u);
}

/* nits to a level, against the panel's normal range (linear, as the range's two ends are given; the panel's own curve is
 * not known here) */
static inline int
lga_panel_level_of_nits(int kind, uint8_t rev, uint32_t nits)
{
	const struct gs_panel_brightness *b = lga_panel_brightness_of(kind, rev);
	uint32_t lo = b != 0 ? b->nits_min : 2, hi = b != 0 ? b->nits_max : 1200;      /* either: the smaller range */

	if (nits <= lo) {
		return 0;
	}
	if (nits >= hi) {
		return 255;
	}
	return (int)(((nits - lo) * 255u + (hi - lo) / 2) / (hi - lo));
}

/* the three bytes of "set display brightness": 0x51, then the DBV's high byte, then its low byte */
static inline void
lga_panel_brightness_cmd(uint16_t dbv, uint8_t out[3])
{
	out[0] = GS_DCS_SET_BRIGHTNESS;
	out[1] = (uint8_t)(dbv >> 8);
	out[2] = (uint8_t)(dbv & 0xFF);
}

/* the DBV in a 0x52 answer, read the same way round */
static inline uint16_t
lga_panel_dbv_of_reply(const uint8_t b[2])
{
	return (uint16_t)((b[0] << 8) | b[1]);
}

/* CRI header words */
static inline uint32_t
lga_cri_long(uint8_t data_type, uint16_t count, int lp)
{
	return (uint32_t)data_type | (uint32_t)count << 8 | LGA_HDR_LONG | (lp ? LGA_HDR_LP : 0);
}

static inline uint32_t
lga_cri_short(uint8_t data_type, uint8_t b0, uint8_t b1, int lp)
{
	return (uint32_t)data_type | (uint32_t)b0 << 8 | (uint32_t)b1 << 16 | (lp ? LGA_HDR_LP : 0);
}

static inline uint32_t
lga_cri_read(uint8_t dcs, int lp)
{
	return (uint32_t)DSI_DT_DCS_READ | (uint32_t)dcs << 8 | LGA_HDR_READ | (lp ? LGA_HDR_LP : 0);
}

/* a long packet's payload as the words written to CRI_TX_PLD, little-endian, the last one padded with zeros; returns how
 * many words (at most max) */
static inline int
lga_cri_words(const uint8_t *bytes, uint32_t len, uint32_t *words, int max)
{
	int n = 0;

	for (uint32_t i = 0; i < len; i += 4) {
		uint32_t w = 0;
		if (n >= max) {
			return -1;
		}
		for (uint32_t j = 0; j < 4 && i + j < len; j++) {
			w |= (uint32_t)bytes[i + j] << (8 * j);
		}
		words[n++] = w;
	}
	return n;
}

/* a short read's answer, from CRI_RX_HDR: the data type in bits 5:0 and up to two bytes in 23:8; a long one has its word
 * count in 23:8 and the bytes in CRI_RX_PLD. 1 when it is a DCS read answer (short, one or two bytes, or long). */
static inline int
lga_cri_reply_is_data(uint32_t hdr)
{
	uint8_t dt = hdr & 0x3F;

	return dt == 0x21 || dt == 0x22 || dt == 0x1C || dt == 0x1A;   /* DCS short 1/2 byte; DCS long; generic long */
}

static inline int
lga_cri_reply_is_long(uint32_t hdr)
{
	uint8_t dt = hdr & 0x3F;

	return dt == 0x1C || dt == 0x1A;
}

/*
 * Every DCS command this driver may send, by its bytes: the brightness (0x51 and two bytes), display off (0x28) and on
 * (0x29), sleep in (0x10) and out (0x11), the empty command (0x00), and the two panels' refresh-rate commands exactly as
 * hakios.gs_panels.h has them (flea: 0xF0 0x5A 0x5A, 0x83 with 0x08 or 0x00, 0xF7 0x2F, 0xF0 0xA5 0xA5; fleb: 0x2F with
 * 0x02 or 0x00). A command that is not one of these is not sent, whatever asks.
 */
static inline bool
lga_panel_may_send(const uint8_t *b, uint32_t len)
{
	if (b == 0) {
		return false;
	}
	if (len == 1) {
		return b[0] == 0x28 || b[0] == 0x29 || b[0] == 0x10 || b[0] == 0x11 || b[0] == 0x00;
	}
	if (len == 2) {
		return (b[0] == 0x83 && (b[1] == 0x08 || b[1] == 0x00)) || (b[0] == 0xF7 && b[1] == 0x2F) ||
		       (b[0] == 0x2F && (b[1] == 0x02 || b[1] == 0x00));
	}
	if (len == 3) {
		return b[0] == GS_DCS_SET_BRIGHTNESS || (b[0] == 0xF0 && ((b[1] == 0x5A && b[2] == 0x5A) || (b[1] == 0xA5 && b[2] == 0xA5)));
	}
	return false;
}

/* a command as the DSI packet it is sent as: one byte a DCS short write, two a DCS short write with a parameter (both
 * whole in the header word), more a DCS long write with its bytes in `words`. Returns how many payload words (0 for a
 * short packet), or -1 for no command or more than `max` words hold. Low-power, as every command of this driver is. */
static inline int
lga_cri_cmd(const uint8_t *bytes, uint32_t len, uint32_t *hdr, uint32_t *words, int max)
{
	if (bytes == 0 || len == 0 || len > 0xFFFF) {
		return -1;
	}
	if (len == 1) {
		*hdr = lga_cri_short(DSI_DT_DCS_SHORT_WRITE_0, bytes[0], 0, 1);
		return 0;
	}
	if (len == 2) {
		*hdr = lga_cri_short(DSI_DT_DCS_SHORT_WRITE_1, bytes[0], bytes[1], 1);
		return 0;
	}
	*hdr = lga_cri_long(DSI_DT_DCS_LONG_WRITE, (uint16_t)len, 1);
	return lga_cri_words(bytes, len, words, max);
}

/* does a rate fit the panel's DSI link (hakios.disp_timing.h: the whole compressed picture every frame)? */
static inline bool
lga_panel_hz_fits(int kind, uint32_t hz)
{
	const struct gs_panel_fact *p;

	if (kind < 0 || kind >= GS_PANEL_COUNT) {
		return false;
	}
	p = &gs_panels[kind];
	return disp_dsi_fits(p->hdisplay, p->vdisplay, p->dsc_bpp_x16, hz, p->dsi_mbps, p->lanes);
}

/* the commands that put a panel at 60 or 120 Hz, or 0: the panel has to be known (the two panels' commands are not each
 * other's), the rate one of the two and one the link carries, and the revision not the one that needs more than is here.
 * On a panel that has such a revision, a revision that could not be read might be it: no rate then either. */
static inline const struct gs_panel_seq *
lga_panel_hz_seq(int kind, uint8_t rev, uint32_t hz)
{
	if (kind < 0 || kind >= GS_PANEL_COUNT || (hz != 60 && hz != 120) || !lga_panel_hz_fits(kind, hz)) {
		return 0;
	}
	if (gs_panels[kind].hz_more_rev != GS_REV_NONE && (rev == gs_panels[kind].hz_more_rev || rev == GS_REV_UNKNOWN)) {
		return 0;
	}
	return hz == 60 ? &gs_panels[kind].hz_60 : &gs_panels[kind].hz_120;
}

/* the commands that put a panel to sleep or wake it. They are the standard ones on both panels and differ only in the
 * waits: a panel that is not known gets the one with the longer waits (fleb's) */
static inline const struct gs_panel_seq *
lga_panel_power_seq(int kind, bool on)
{
	const struct gs_panel_fact *p = &gs_panels[(kind >= 0 && kind < GS_PANEL_COUNT) ? kind : GS_PANEL_FLEB];

	return on ? &p->on : &p->off;
}

/* is every command of a sequence one that may be sent, and the sequence whole? */
static inline bool
lga_panel_seq_ok(const struct gs_panel_seq *seq)
{
	if (seq == 0 || seq->count == 0 || seq->count > GS_PANEL_SEQ_CMDS) {
		return false;
	}
	for (uint32_t i = 0; i < seq->count; i++) {
		if (seq->cmd[i].len == 0 || seq->cmd[i].len > GS_PANEL_CMD_BYTES || !lga_panel_may_send(seq->cmd[i].bytes, seq->cmd[i].len)) {
			return false;
		}
	}
	return true;
}

#endif /* HAKIOS_LGA_PANEL_H */
