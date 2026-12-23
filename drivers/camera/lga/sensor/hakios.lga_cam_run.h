/* SPDX-License-Identifier: MIT-0 */
/*
 * One of the Pixel 10's sensors told its mode (hakios.lga_cam_mode.h), its exposure, and to stream or to stop. The camera
 * has power and has said who it is (hakios.lga_cam_seq.h).
 *
 *   lga_cam_mode_set()      the settings; `table` is the phone's own list, checked by lga_cam_table_whole(), or NULL when
 *                           the mode needs none
 *   lga_cam_expose()        exposure and gain, held inside the mode's limits, all taken by the same frame
 *   lga_cam_test_colours()  flat colours in place of what the lens sees; lga_cam_test_over(): the lens's picture again
 *   lga_cam_stream()        go, or stop; the frame under way still comes
 *
 * Plain C, tested as hakios.lga_fe.h says; sources as hakios.lga_cam_mode.h. Not run on a phone.
 */
#ifndef _HAKIOS_LGA_CAM_RUN_H_
#define _HAKIOS_LGA_CAM_RUN_H_

#include "hakios.lga_cam_mode.h"
#include "hakios.lga_cam_seq.h"

#define LGA_CAM_STREAM          0x0100
#define LGA_CAM_HOLD            0x0104          /* what follows is taken by one frame, together */
#define LGA_CAM_LINES           0x0202
#define LGA_CAM_AGAIN           0x0204
#define LGA_CAM_DGAIN           0x020e
#define LGA_CAM_FRAME_LINES     0x0340

/* a register of two bytes, on every sensor; the Sony counts them as two of one */
static inline const char *
lga_cam_wr16(const struct lga_cam_board *b, const struct lga_cam_part *part, uint16_t reg, uint16_t value)
{
	const uint8_t tx[4] = { (uint8_t)(reg >> 8), (uint8_t)reg, (uint8_t)(value >> 8), (uint8_t)value };
	return b->message(b->ctx, part->bus, part->addr, tx, sizeof(tx), NULL, 0);
}

static inline const char *
lga_cam_pairs(const struct lga_cam_board *b, const struct lga_cam_part *part, const uint8_t *p, uint32_t pairs)
{
	const char *why = NULL;
	for (; why == NULL && pairs > 0; pairs--, p += LGA_CAM_PAIR) {
		struct lga_cam_pair is;
		if (!lga_cam_table_pair(p, &is)) {
			why = "a sensor's settings have something else among them";
		} else if (is.reg == LGA_CAM_PAIR_WAIT) {
			b->power->wait_us(b->power->ctx, is.value);
		} else {
			why = lga_cam_wr16(b, part, (uint16_t)is.reg, (uint16_t)is.value);
		}
	}
	return why;
}

static inline const char *
lga_cam_words(const struct lga_cam_board *b, const struct lga_cam_part *part, const struct lga_cam_word *w, size_t n)
{
	const char *why = NULL;
	for (; why == NULL && n > 0; n--, w++) {
		for (unsigned i = 0; why == NULL && i < w->count; i++) {
			const uint16_t reg = (uint16_t)(w->reg + i * w->bytes);
			why = w->bytes == 2 ? lga_cam_wr16(b, part, reg, w->value) : lga_cam_wr(b, part, reg, w->value);
		}
	}
	return why;
}

static inline const char *
lga_cam_mode_set(const struct lga_cam_board *b, const struct lga_cam_part *part, const struct lga_cam_mode *m, const uint8_t *table)
{
	const char *why = NULL;
	if (m->table != NULL) {
		why = table == NULL ? "the sensor needs its settings from the phone's /vendor" : lga_cam_table_whole(m->table, table);
		if (why == NULL) {
			why = lga_cam_pairs(b, part, table + m->table->before * LGA_CAM_PAIR, m->table->pairs);
		}
		if (why == NULL) {
			why = lga_cam_pairs(b, part, table, m->table->before);
		}
	}
	if (why == NULL) {
		why = lga_cam_words(b, part, m->words, m->nwords);
	}
	/* the long lists end on a page of their own: the registers below are on this one */
	return why != NULL || part->data_bytes != 2 ? why : lga_cam_wr16(b, part, 0xfcfc, 0x4000);
}

struct lga_cam_exposure {
	uint32_t lines;
	uint32_t again, dgain;                  /* 0x100 is 1x */
	uint32_t frame_lines;
};

/* the analog gain's register value; and what gain that is */
static inline uint16_t
lga_cam_again_reg(const struct lga_cam_mode *m, uint32_t again)
{
	return (uint16_t)(m->sony ? 1024 - (1024u * 0x100 + again - 1) / again : again / 8);
}

static inline uint32_t
lga_cam_again_is(const struct lga_cam_mode *m, uint16_t reg)
{
	return m->sony ? 1024u * 0x100 / (1024u - reg) : reg * 8u;
}

/* what was asked, brought inside the limits: exposure first, then the analog gain, the rest digital */
static inline struct lga_cam_exposure
lga_cam_exposure_for(const struct lga_cam_mode *m, uint32_t lines, uint32_t gain)
{
	struct lga_cam_exposure e = { .frame_lines = m->frame_lines };
	uint32_t want = gain < 0x100 ? 0x100 : gain;
	if (want > m->again_most * (m->dgain_most >> 8)) {
		want = m->again_most * (m->dgain_most >> 8);
	}
	e.lines = lines < m->least_lines ? m->least_lines : lines;
	if (e.lines > 0xffffu - m->margin) {
		e.lines = 0xffffu - m->margin;
	}
	if (e.lines + m->margin > e.frame_lines) {
		e.frame_lines = e.lines + m->margin;    /* a longer exposure than the frame: fewer frames a second */
	}
	e.again = lga_cam_again_is(m, lga_cam_again_reg(m, want > m->again_most ? m->again_most : want));
	e.dgain = want * 0x100 / e.again;
	e.dgain = e.dgain < 0x100 ? 0x100 : e.dgain > m->dgain_most ? m->dgain_most : e.dgain;
	return e;
}

static inline const char *
lga_cam_expose(const struct lga_cam_board *b, const struct lga_cam_part *part, const struct lga_cam_mode *m, const struct lga_cam_exposure *e)
{
	const char *over, *why = part->data_bytes == 2 ? lga_cam_wr16(b, part, LGA_CAM_HOLD, 0x0101) : lga_cam_wr(b, part, LGA_CAM_HOLD, 1);
	if (why == NULL) {
		why = lga_cam_wr16(b, part, LGA_CAM_DGAIN, (uint16_t)e->dgain);
	}
	if (why == NULL) {
		why = lga_cam_wr16(b, part, LGA_CAM_AGAIN, lga_cam_again_reg(m, e->again));
	}
	if (why == NULL) {
		why = lga_cam_wr16(b, part, LGA_CAM_LINES, (uint16_t)e->lines);
	}
	if (why == NULL) {
		why = lga_cam_wr16(b, part, LGA_CAM_FRAME_LINES, (uint16_t)e->frame_lines);
	}
	/* let go whatever happened, or the sensor takes nothing any more */
	over = part->data_bytes == 2 ? lga_cam_wr16(b, part, LGA_CAM_HOLD, 0x0001) : lga_cam_wr(b, part, LGA_CAM_HOLD, 0);
	return why != NULL ? why : over;
}

static inline const char *
lga_cam_stream(const struct lga_cam_board *b, const struct lga_cam_part *part, const struct lga_cam_mode *m, bool on)
{
	return lga_cam_wr(b, part, LGA_CAM_STREAM, on ? m->stream_on : m->stream_off);
}

/* the sensor's own flat colours in place of the picture, a different one for each: they say which place of its 2x2 pattern
 * is which colour (MIPI's test pattern 1) */
#define LGA_CAM_TEST            0x0600
#define LGA_CAM_TEST_RED        0x300
#define LGA_CAM_TEST_GREEN_RED  0x200           /* the green on red's lines */
#define LGA_CAM_TEST_BLUE       0x100
#define LGA_CAM_TEST_GREEN_BLUE 0x180

static inline const char *
lga_cam_test_colours(const struct lga_cam_board *b, const struct lga_cam_part *part)
{
	static const uint16_t values[] = { 1, LGA_CAM_TEST_RED, LGA_CAM_TEST_GREEN_RED, LGA_CAM_TEST_BLUE, LGA_CAM_TEST_GREEN_BLUE };
	const char *why = NULL;
	for (unsigned i = 0; why == NULL && i < sizeof(values) / sizeof(values[0]); i++) {
		why = lga_cam_wr16(b, part, (uint16_t)(LGA_CAM_TEST + 2 * i), values[i]);
	}
	return why;
}

static inline const char *
lga_cam_test_over(const struct lga_cam_board *b, const struct lga_cam_part *part)
{
	return lga_cam_wr16(b, part, LGA_CAM_TEST, 0);
}

#endif /* _HAKIOS_LGA_CAM_RUN_H_ */
