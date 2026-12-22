/*
 * The Galaxy S9's panel (Samsung S6E3HA8, bsd/dev/hakios.s6e3ha8.c): its colour, which the panel's own colour block
 * (Samsung's "mDNIe") sets after the picture arrives. Plain C, no kernel call: the driver includes it, and
 * tools/s6e3ha8-color-test.sh builds it on the host to check it.
 *
 * Facts used (no table copied; source: LineageOS android_kernel_samsung_universal9810 lineage-17.1,
 * drivers/video/fbdev/exynos/panel/s6e3ha8/s6e3ha8.h and s6e3ha8_star_a3_s0_panel_mdnie.h, GPL, read for these facts):
 *   - the block is three registers, written with the level-2 key open: DF (55 bytes), DE (187), DD (19);
 *   - DF byte 0 turns its parts on: 0x00 is Samsung's bypass, 0x01 its "auto" mode (the part below alone), 0x11 its
 *     tuned modes (that and another part, bytes 1-18);
 *   - DF bytes 31-54 are the SCR: where each corner of the RGB cube is drawn, as the panel's own red, green and blue,
 *     the grays and colours between them by interpolation. Pairs of corners per channel, (C,R) (M,G) (Y,B) (W,K):
 *     DF[31 + 6p + 2c] is the pair's first corner's channel c, DF[32 + 6p + 2c] its second's. The identity (every
 *     corner where it is) is the bypass;
 *   - DF bytes 19-30 repeat the red, yellow, magenta and white corners, as triples (Samsung's tables keep them equal);
 *   - Samsung's tuned modes all draw white at (FF, F7, EF): the panel's white taken to D65 (Samsung's calibration).
 *
 * The modes (boot-arg panel_color=):
 *   1  "d65" (the default): the panel's own gamut, white at D65. The S9's panel's gamut is about Display P3's (iOS's,
 *      what the donor iPhone's apps are drawn for); its native white is bluer than D65. Every corner where it is but
 *      white, DF byte 0 0x01 (the SCR alone, as Samsung's "auto"); bytes 1-18 as the panel had them.
 *   2  "native": the SCR on with every corner where it is (the d65 mode without its white), for an A/B.
 *   3  "bypass": DF byte 0 0x00 and the identity SCR.
 *   0  nothing written: the panel as the boot loader left it (it is read and logged in every mode).
 * The gamma is not this block's: register CA (hakios.s6e3ha8_gamma.h), on a 2.2 curve.
 */
#ifndef HAKIOS_S6E3HA8_COLOR_H
#define HAKIOS_S6E3HA8_COLOR_H

#include <stdbool.h>
#include <stdint.h>

#define HA8_DF          0xDF
#define HA8_DE          0xDE
#define HA8_DD          0xDD
#define HA8_DF_LEN      55
#define HA8_DE_LEN      187
#define HA8_DD_LEN      19
#define HA8_SCR_AT      31      /* the eight corners, 24 bytes */
#define HA8_SCR_MIRROR  19      /* red, yellow, magenta, white again, as triples */

enum ha8_color_mode { HA8_COLOR_ASIS = 0, HA8_COLOR_D65 = 1, HA8_COLOR_NATIVE = 2, HA8_COLOR_BYPASS = 3 };

/* the corners: C R M G Y B W K, in DF's order of pairs */
enum ha8_corner { HA8_C, HA8_R, HA8_M, HA8_G, HA8_Y, HA8_B, HA8_W, HA8_K, HA8_CORNERS };

/* a corner's place in the cube (its red, green and blue all 0 or FF) */
static const uint8_t ha8_cube[HA8_CORNERS][3] = {
	[HA8_C] = { 0x00, 0xFF, 0xFF }, [HA8_R] = { 0xFF, 0x00, 0x00 }, [HA8_M] = { 0xFF, 0x00, 0xFF },
	[HA8_G] = { 0x00, 0xFF, 0x00 }, [HA8_Y] = { 0xFF, 0xFF, 0x00 }, [HA8_B] = { 0x00, 0x00, 0xFF },
	[HA8_W] = { 0xFF, 0xFF, 0xFF }, [HA8_K] = { 0x00, 0x00, 0x00 },
};

/* D65 white on this panel (the fact above) */
static const uint8_t ha8_white_d65[3] = { 0xFF, 0xF7, 0xEF };

static inline unsigned
ha8_scr_index(enum ha8_corner k, unsigned c)
{
	return HA8_SCR_AT + 6 * ((unsigned)k / 2) + 2 * c + ((unsigned)k & 1);
}

static inline void
ha8_scr_get(const uint8_t df[HA8_DF_LEN], enum ha8_corner k, uint8_t rgb[3])
{
	for (unsigned c = 0; c < 3; c++) {
		rgb[c] = df[ha8_scr_index(k, c)];
	}
}

static inline void
ha8_scr_set(uint8_t df[HA8_DF_LEN], enum ha8_corner k, const uint8_t rgb[3])
{
	static const int mirror[HA8_CORNERS] = { -1, 0, 2, -1, 1, -1, 3, -1 };   /* R Y M W at 19, 22, 25, 28 */

	for (unsigned c = 0; c < 3; c++) {
		df[ha8_scr_index(k, c)] = rgb[c];
		if (mirror[k] >= 0) {
			df[HA8_SCR_MIRROR + 3 * (unsigned)mirror[k] + c] = rgb[c];
		}
	}
}

static inline const char *
ha8_color_name(uint32_t mode)
{
	return mode == HA8_COLOR_D65 ? "d65" : mode == HA8_COLOR_NATIVE ? "native" : mode == HA8_COLOR_BYPASS ? "bypass" :
	       mode == HA8_COLOR_ASIS ? "as the boot loader left it" : "unknown";
}

/* does the SCR draw every corner where it is (white aside, when `but_white') */
static inline bool
ha8_scr_identity(const uint8_t df[HA8_DF_LEN], bool but_white)
{
	for (unsigned k = 0; k < HA8_CORNERS; k++) {
		uint8_t rgb[3];

		ha8_scr_get(df, (enum ha8_corner)k, rgb);
		if ((k != HA8_W || !but_white) && (rgb[0] != ha8_cube[k][0] || rgb[1] != ha8_cube[k][1] ||
		    rgb[2] != ha8_cube[k][2])) {
			return false;
		}
	}
	return true;
}

/*
 * The DF to send for `mode', from the DF the panel had (`now', read at start): false for panel_color=0 or an unknown
 * mode (nothing to send). Bytes 1-18 (the other part's settings, off in these modes) are kept as read.
 */
static inline bool
ha8_color_df(uint32_t mode, const uint8_t now[HA8_DF_LEN], uint8_t out[HA8_DF_LEN])
{
	if (mode != HA8_COLOR_D65 && mode != HA8_COLOR_NATIVE && mode != HA8_COLOR_BYPASS) {
		return false;
	}
	for (unsigned i = 0; i < HA8_DF_LEN; i++) {
		out[i] = now[i];
	}
	for (unsigned k = 0; k < HA8_CORNERS; k++) {
		ha8_scr_set(out, (enum ha8_corner)k, ha8_cube[k]);
	}
	out[0] = mode == HA8_COLOR_BYPASS ? 0x00 : 0x01;
	if (mode == HA8_COLOR_D65) {
		ha8_scr_set(out, HA8_W, ha8_white_d65);
	}
	return true;
}

#endif /* HAKIOS_S6E3HA8_COLOR_H */
