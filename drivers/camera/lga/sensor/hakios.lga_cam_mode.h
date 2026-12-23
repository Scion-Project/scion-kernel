/* SPDX-License-Identifier: MIT-0 */
/*
 * What each of the Pixel 10's four sensors is told to take a picture, one mode each: the whole picture at 30 frames a second
 * and 10 bits, which needs the fewest settings. Two kinds of settings: the short ones, written here by what they mean (the
 * registers up to 0x0fff are MIPI's camera command set, the others the makers' own), and the long lists the Samsung sensors
 * start from, which come from the phone at run time (hakios.lga_cam_table.h). The ultra-wide needs none of those.
 *
 * Plain C, tested as hakios.lga_fe.h says. Sources: read from the phone's own camera library by a separate reader, who wrote
 * the numbers down; nobody who wrote this file has opened it. The colours' order was not found there. Not run on a phone.
 */
#ifndef _HAKIOS_LGA_CAM_MODE_H_
#define _HAKIOS_LGA_CAM_MODE_H_

#include "hakios.lga_cam_link.h"
#include "hakios.lga_cam_parts.h"
#include "hakios.lga_cam_table.h"

/* `count` registers in a row from `reg` on take the same value: a byte each, or two bytes each, the high one first */
struct lga_cam_word {
	uint16_t reg, value;
	uint8_t bytes, count;
};

struct lga_cam_mode {
	uint16_t width, height;
	uint32_t frame_lines, line_pixels, pixel_khz;
	uint8_t link;                           /* LGA_CAM_LINK_* */
	uint16_t rate;                          /* lga_cam_link_up()'s */
	uint32_t gap_frame, gap_line;           /* hakios.lga_fe_stream.h's */
	const struct lga_cam_table *table;      /* first, from the phone; `before` pairs of it come last. NULL: none */
	const struct lga_cam_word *words;
	uint16_t nwords;
	uint16_t stream_on, stream_off;         /* to 0x0100 */
	/* exposure: lines, and gains with 0x100 for 1x */
	uint16_t least_lines, margin;           /* the exposure stays this far below the frame's length */
	uint32_t again_most, dgain_most;
	bool sony;                              /* its analog gain is 1024 - 1024 / gain, not 32 x gain */
};

#define B(reg, v)               { reg, v, 1, 1 }
#define W(reg, v)               { reg, v, 2, 1 }
#define ZEROS(reg, n)           { reg, 0, 2, n }

static const struct lga_cam_word lga_cam_words_wide[] = {
	/* once after power-up: the clock (24.576 MHz), what else it sends, upright; then the maker's own, as they are */
	B(0x0136, 0x18), B(0x0137, 0x93), B(0x3040, 2), B(0x3041, 2), B(0x0101, 0), B(0x300b, 0), B(0x4516, 0x3e), B(0x4518, 0x56),
	B(0x451a, 0x02), B(0x451b, 0xdb), B(0x4527, 0x00), B(0x4528, 0xff), B(0x45be, 0x4b), B(0x45bf, 0xcc), B(0x45c6, 0x4b),
	B(0x45c7, 0xcc), B(0x4879, 0), B(0x70b0, 0), B(0x70a8, 0xff), B(0x4012, 0x00), B(0x4013, 0xdf), B(0x7088, 0), B(0x4108, 1),
	B(0x4109, 7),
	/* the mode: raw 10, four lanes, the frame, the part read (all of it), its size, no binning */
	B(0x0112, 10), B(0x0113, 10), B(0x0114, 3), W(0x0342, 5192), W(0x0340, 3208), W(0x0344, 0), W(0x0346, 0), W(0x0348, 4207),
	W(0x034a, 3119), W(0x034c, 4208), W(0x034e, 3120), B(0x0900, 0), B(0x0901, 0x11), B(0x0902, 0),
	/* the picture's clock, the link's, and the link's rate (4 x 1105.92 Mb/s) and timing */
	B(0x0301, 4), B(0x0303, 2), B(0x0305, 3), W(0x0306, 122), B(0x030b, 1), B(0x030d, 3), W(0x030e, 135), B(0x0700, 0), B(0x0701, 48),
	W(0x0820, 4423), B(0x0808, 2), W(0x080a, 223), W(0x080c, 71), W(0x080e, 135), W(0x0810, 71), W(0x0812, 87), W(0x0814, 71),
	W(0x0816, 295), W(0x0818, 63),
	/* an exposure to begin with, and the maker's own */
	W(0x0202, 3198), W(0x0204, 0), W(0x020e, 256), B(0x3130, 1), B(0x3100, 5), B(0x7013, 1), B(0x0b06, 1), W(0x3120, 0x000f),
	W(0x3122, 0x0077),
};

/* the two 3J1: the maker's own registers are on page 0x2000 of 0xfcfc, the public ones on 0x4000 */
#define LGA_3J1_BEGIN           W(0xfcfc, 0x4000), W(0x6000, 0x0005), W(0xfcfc, 0x2000), W(0x0d9c, 0x000a), W(0x0e5c, 0x1619), \
	W(0x0e5a, 0x001b), W(0x0e8a, 0x0145), W(0x0ec0, 0x0101)
#define LGA_3J1_PRIVATE         W(0x1334, 0x0a01), W(0x1336, 0x03f1), W(0x2874, 0x0017), W(0x2b14, 0x004e), W(0x3bc0, 0x0300), \
	W(0x3bde, 0x0d0f), W(0x3be2, 0x0102), W(0x3be8, 0x0000), W(0x3bea, 0x0880), W(0x3bec, 0x4d04), W(0x3bee, 0x0408), \
	W(0x3bfc, 0x02fd), W(0x3bfe, 0x22ef), W(0x3c00, 0x00a5), W(0x3c04, 0x0637), W(0x3d28, 0x48aa), W(0x3d2a, 0x0c4a), \
	W(0x3d32, 0x0130), W(0x3d36, 0x0101), W(0x42e0, 0x0200), ZEROS(0x4c84, 16), ZEROS(0x4fc8, 16), W(0x53b0, 0x0100), \
	W(0x5a40, 0x0100), W(0x5a42, 0x0000)
/* four lanes; the clock; the picture's clocks, the link's; then what differs; then no skipping, no scaling, the focus picture, the timing */
#define LGA_3J1_CLOCKS          W(0xfcfc, 0x4000), W(0x0114, 0x0301), W(0x0136, 0x1894), W(0x0300, 5), W(0x0302, 1), W(0x0304, 3), \
	W(0x0306, 247), W(0x0308, 8), W(0x030a, 1), W(0x030c, 1), W(0x030e, 4), W(0x0310, 271), W(0x0312, 1)
#define LGA_3J1_END             ZEROS(0x0350, 2), W(0x0382, 1), W(0x0386, 1), W(0x0404, 0x1000), W(0x0900, 0x0011), W(0x0b02, 0x0103), \
	W(0x0b04, 1), W(0x0b80, 0x0100), ZEROS(0x0b88, 4), W(0x080e, 0x0906), W(0x0810, 0x0705), W(0x0812, 0x1007), W(0x0814, 0x1605), \
	W(0x0816, 0x0a00), W(0x6000, 0x0085), W(0x6214, 0x7970)

static const struct lga_cam_word lga_cam_words_tele[] = {
	LGA_3J1_BEGIN, W(0x0ee2, 0x0010), LGA_3J1_PRIVATE, W(0x5b7c, 0), W(0x5b7e, 0x0050), W(0x5b84, 0x0020), LGA_3J1_CLOCKS,
	W(0x0340, 2874), W(0x0342, 9384), W(0x0344, 0), W(0x0346, 0), W(0x0348, 7967), W(0x034a, 2735), W(0x034c, 3976), W(0x034e, 2736),
	LGA_3J1_END,
};
static const struct lga_cam_word lga_cam_words_front[] = {
	LGA_3J1_BEGIN, W(0x0ee2, 0x00a7), LGA_3J1_PRIVATE, LGA_3J1_CLOCKS,
	W(0x0340, 3200), W(0x0342, 8448), W(0x0344, 136), W(0x0346, 0), W(0x0348, 7815), W(0x034a, 2735), W(0x034c, 3840), W(0x034e, 2736),
	LGA_3J1_END,
};
#undef LGA_3J1_BEGIN
#undef LGA_3J1_PRIVATE
#undef LGA_3J1_CLOCKS
#undef LGA_3J1_END
#undef B
#undef W
#undef ZEROS

static inline const struct lga_cam_mode *
lga_cam_mode(unsigned cam)
{
#define WORDS(w)                .words = w, .nwords = sizeof(w) / sizeof(w[0])
	/* the gaps: stock's for the ultra-wide; for the others its formula, 920 to a microsecond, of the time between two frames */
	static const struct lga_cam_mode modes[LGA_CAMS] = {
		[LGA_CAM_MAIN] = {
			.width = 4000, .height = 3000, .frame_lines = 9320, .line_pixels = 5600, .pixel_khz = 1572860,
			.link = LGA_CAM_LINK_MAIN, .rate = LGA_CPHY_MSPS, .gap_frame = 0x13be16e, .gap_line = 0x1500, .table = &lga_cam_table_gn8,
			.stream_on = 0x0100, .stream_off = 0, .least_lines = 16, .margin = 48, .again_most = 64 << 8, .dgain_most = 0x3e6,
		},
		[LGA_CAM_ULTRAWIDE] = {
			.width = 4208, .height = 3120, .frame_lines = 3208, .line_pixels = 5192, .pixel_khz = 499712,
			.link = LGA_CAM_LINK_WIDE, .rate = 1106, .gap_frame = 0xcd610, .gap_line = 0x14e8, WORDS(lga_cam_words_wide),
			.stream_on = 1, .stream_off = 0, .least_lines = 1, .margin = 10, .again_most = 16 << 8, .dgain_most = 6 << 8, .sony = true,
		},
		[LGA_CAM_TELE] = {
			.width = 3976, .height = 2736, .frame_lines = 2874, .line_pixels = 9384, .pixel_khz = 809370,
			.link = LGA_CAM_LINK_SHARED, .rate = 1665, .gap_frame = 0x167600, .gap_line = 0x1500, .table = &lga_cam_table_tele,
			WORDS(lga_cam_words_tele),
			.stream_on = 0x0100, .stream_off = 0, .least_lines = 4, .margin = 6, .again_most = 16 << 8, .dgain_most = 6 << 8,
		},
		[LGA_CAM_FRONT] = {
			.width = 3840, .height = 2736, .frame_lines = 3200, .line_pixels = 8448, .pixel_khz = 811006,
			.link = LGA_CAM_LINK_SHARED, .rate = 1665, .gap_frame = 0x43d9d5, .gap_line = 0x1500, .table = &lga_cam_table_front,
			WORDS(lga_cam_words_front),
			.stream_on = 0x0100, .stream_off = 0, .least_lines = 4, .margin = 6, .again_most = 16 << 8, .dgain_most = 6 << 8,
		},
	};
#undef WORDS
	return cam < LGA_CAMS ? &modes[cam] : NULL;
}

static inline uint32_t
lga_cam_line_ns(const struct lga_cam_mode *m)
{
	return (uint32_t)((uint64_t)m->line_pixels * 1000000 / m->pixel_khz);
}

#endif /* _HAKIOS_LGA_CAM_MODE_H_ */
