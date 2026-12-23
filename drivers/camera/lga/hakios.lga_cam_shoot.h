/* SPDX-License-Identifier: MIT-0 */
/*
 * From a powered-up sensor to frames in memory on the Pixel 10: the order in which the sensor (sensor/), its link (link/)
 * and the receiver's stream (frontend/) are started and stopped. The sensor gets its settings first; the link comes up on
 * its resting lanes, then the receiver waits for a frame, and only then does the sensor stream. Backwards when it stops.
 * Whatever fails, what was started is stopped again.
 *
 *   lga_cam_start()         the front end is open (lga_fe_open()), the camera has power and said who it is
 *   lga_cam_frame()         the next finished frame, or why there is none
 *   lga_cam_stop()          after it nothing writes memory and the sensor is quiet; the camera still has power
 *   lga_cam_picture_start(), _stop()        the receiver's own picture, with no camera at all
 *
 * Plain C, tested as hakios.lga_fe.h says. Not run on a phone.
 */
#ifndef _HAKIOS_LGA_CAM_SHOOT_H_
#define _HAKIOS_LGA_CAM_SHOOT_H_

#include "hakios.lga_cam_link.h"
#include "hakios.lga_cam_run.h"
#include "hakios.lga_fe_ring.h"

#define LGA_CAM_STREAM_USED     0               /* of the receiver's seven */
#define LGA_CAM_LOOK_US         500u

struct lga_cam_shoot {
	const struct lga_cam_board *board;
	const struct lga_cam_part *part;
	const struct lga_cam_mode *mode;
	const struct lga_cam_link_part *link;
	struct lga_fe_ring *ring;               /* its memory and its callbacks set by the caller */
	bool test;                              /* the sensor's flat colours, lga_cam_test_colours() */
	uint32_t lanes[2];                      /* what the PHYs said before the sensor streamed ... */
	bool rested;                            /* ... and whether that was every lane at rest */
};

/* the ring's input and output for a camera's whole picture, or the middle of it `width` x `height` big */
static inline void
lga_cam_shape(struct lga_fe_ring *r, const struct lga_cam_mode *m, uint16_t width, uint16_t height)
{
	r->stream = LGA_CAM_STREAM_USED;
	r->in = (struct lga_fe_input){ .width = m->width, .height = m->height, .link = m->link, .gap_frame = m->gap_frame,
		                       .gap_line = m->gap_line };
	r->out.width = width < m->width ? width : m->width;
	r->out.height = height < m->height ? height : m->height;
	/* from an even place, so the colours' order stays the sensor's */
	r->out.x = (uint16_t)((m->width - r->out.width) / 2 & ~1u);
	r->out.y = (uint16_t)((m->height - r->out.height) / 2 & ~1u);
	r->out.stride = (r->out.width * 2u + LGA_FE_ALIGN - 1) / LGA_FE_ALIGN * LGA_FE_ALIGN;
}

static inline const char *
lga_cam_stop(struct lga_cam_shoot *s)
{
	struct lga_fe *fe = s->ring->fe;
	const char *why = lga_cam_stream(s->board, s->part, s->mode, false);
	const char *off = lga_fe_ring_stop(s->ring);
	lga_cam_link_down(fe, s->link);
	return why != NULL ? why : off;
}

static inline const char *
lga_cam_start(struct lga_cam_shoot *s, const uint8_t *table, const struct lga_cam_exposure *e)
{
	struct lga_fe *fe = s->ring->fe;
	const char *why = lga_cam_mode_set(s->board, s->part, s->mode, table);
	s->link = lga_cam_link_part(s->mode->link);
	if (why == NULL) {
		why = lga_cam_expose(s->board, s->part, s->mode, e);
	}
	if (why == NULL && s->test) {
		why = lga_cam_test_colours(s->board, s->part);
	}
	if (why == NULL) {
		why = lga_cam_link_up(fe, s->link, s->mode->rate, s->ring->stream, LGA_FE_RAW10);
	}
	if (why != NULL) {
		return why;
	}
	s->rested = lga_cam_link_rests(fe, s->link, s->lanes);
	why = lga_fe_ring_start(s->ring);
	if (why != NULL) {
		lga_cam_link_down(fe, s->link);
		return why;
	}
	why = lga_cam_stream(s->board, s->part, s->mode, true);
	if (why != NULL) {
		(void)lga_cam_stop(s);
	}
	return why;
}

static inline const char *
lga_cam_frame(struct lga_fe_ring *r, uint32_t ms, unsigned *slot, uint64_t *number)
{
	for (uint32_t us = 0; us <= ms * 1000; us += LGA_CAM_LOOK_US) {
		if (lga_fe_ring_look(r, slot, number)) {
			return NULL;
		}
		r->fe->wait_us(r->fe->ctx, LGA_CAM_LOOK_US);
	}
	return "no frame arrived";
}

/* ten-bit colours, by place; the generator counts in fourteen */
static inline const char *
lga_cam_picture_start(struct lga_fe_ring *r, const uint16_t colour[4])
{
	const uint16_t fourteen[4] = { (uint16_t)(colour[0] << 4), (uint16_t)(colour[1] << 4), (uint16_t)(colour[2] << 4), (uint16_t)(colour[3] << 4) };
	const char *why;
	r->in.generated = true;
	lga_fe_picture_set(r->fe, r->stream, &r->in, fourteen);
	why = lga_fe_ring_start(r);
	if (why == NULL) {
		lga_fe_picture_run(r->fe, r->stream, true);
	}
	return why;
}

static inline const char *
lga_cam_picture_stop(struct lga_fe_ring *r)
{
	lga_fe_picture_run(r->fe, r->stream, false);
	return lga_fe_ring_stop(r);
}

#endif /* _HAKIOS_LGA_CAM_SHOOT_H_ */
