/* SPDX-License-Identifier: MIT-0 */
/*
 * One image stream of the Pixel 10's camera receiver: what of a link it takes, and its own memory writer, which stores the
 * picture as it came from the sensor. Also the receiver's picture generator, which needs neither a sensor nor a link.
 *
 *   lga_fe_stream_set()     once per start: which link and what data, the size, the reports wanted
 *   lga_fe_stream_arm()     before each frame: where it goes. The hardware takes this at the next frame's start; a frame
 *                           that starts with nothing armed is not written
 *   lga_fe_stream_on()      after the first arm, and before the sensor is told to stream
 *   lga_fe_stream_news()    what happened since the last look (LGA_FE_START, LGA_FE_DONE ...)
 *   lga_fe_stream_off()     after the sensor's last frame; whatever it was doing, the writer is idle afterwards or this says so
 *
 * A pixel is 16 bits in memory. Whether its ten bits are the low or the high ones is for the first picture to tell.
 * Plain C, tested as hakios.lga_fe.h says. Sources as there; the kinds of data are MIPI CSI-2's numbers. Not run on a phone.
 */
#ifndef _HAKIOS_LGA_FE_STREAM_H_
#define _HAKIOS_LGA_FE_STREAM_H_

#include "hakios.lga_fe.h"

#define LGA_FE_STREAMS          7
#define LGA_FE_STREAM(i)        (0xa49000u + 0x1000u * (i))
#define  LGA_FE_S_ABORTED       0x004u          /* bit 0; written back to clear */
#define  LGA_FE_S_ALLOWED       0x040u          /* the writer may run */
#define  LGA_FE_S_READY         0x044u          /* the next frame's settings are complete */
#define  LGA_FE_S_NEWS          0x04cu          /* LGA_FE_START ...; written back to clear */
#define  LGA_FE_S_WANTED        0x054u
#define  LGA_FE_S_ERRORS        0x088u          /* written back to clear */
#define  LGA_FE_S_TELL_START    0x100u
#define  LGA_FE_S_TELL_END      0x104u
#define  LGA_FE_S_TELL_WRITTEN  0x114u
#define  LGA_FE_S_TELL_DONE     0x118u
#define  LGA_FE_S_SIZE          0x154u          /* width, height << 16, as the sensor sends */
#define  LGA_FE_S_GAP_FRAME     0x158u
#define  LGA_FE_S_GAP_LINE      0x15cu
#define  LGA_FE_S_BATCH         0x168u          /* frames in a batch, less one */
#define  LGA_FE_S_SOURCE        0x16cu          /* kind of pixel << 8, link << 24, bit 4: the picture generator */
#define  LGA_FE_S_TAKES         0x170u          /* virtual channel, data type << 8 */
#define  LGA_FE_S_WRITER_ERROR  0x844u
#define  LGA_FE_S_WRITER_BUSY   0x854u
#define  LGA_FE_S_NUMBER        0x408u          /* 64 bits */
#define  LGA_FE_S_RECORD        0x410u          /* 64 bits */
#define  LGA_FE_S_WRITE         0x440u          /* a bit for each frame of the batch */
#define  LGA_FE_S_CROP          0x444u          /* 1: only LGA_FE_S_CROP_SIZE at LGA_FE_S_CROP_AT */
#define  LGA_FE_S_CROP_SIZE     0x448u
#define  LGA_FE_S_CROP_AT       0x44cu
#define  LGA_FE_S_FORMAT        0x450u
#define   LGA_FE_FORMAT_16      2u              /* 16 bits a pixel */
#define  LGA_FE_S_STRIDE        0x454u
#define  LGA_FE_S_ADDRESS       0x4c0u          /* bits 5 to 31, then 32 to 35 */

/* a bit for each stream */
#define LGA_FE_ON               0xa4707cu
#define LGA_FE_OFF              0xa47080u
#define LGA_FE_PICTURES         0xa47084u       /* the picture generators that run */
#define LGA_FE_ABORT            0xa4708cu
#define LGA_FE_COUNT_AGAIN      0xa47090u       /* the frame counter back to 0 */

#define LGA_FE_PICTURE(i)       (0xa70000u + 0x100u * (i))      /* the picture generator of a stream */

#define LGA_FE_START            (1u << 0)
#define LGA_FE_END              (1u << 3)
#define LGA_FE_WRITTEN          (1u << 5)
#define LGA_FE_DONE             (1u << 6)       /* the frame may be used */
#define LGA_FE_NEWS             (LGA_FE_START | LGA_FE_END | LGA_FE_WRITTEN | LGA_FE_DONE)

#define LGA_FE_RAW10            0x2bu           /* the CSI-2 data type */
#define LGA_FE_KIND_RAW10       2u              /* the receiver's own number for it */
#define LGA_FE_GENERATED        (1u << 4)

#define LGA_FE_ALIGN            32u             /* of a line and of an address */
#define LGA_FE_MOST_ADDRESS     (1ULL << 36)
#define LGA_FE_RECORD_BYTES     64u             /* hakios.lga_fe_ring.h reads it */
#define LGA_FE_LAST_FRAME_MS    120             /* the slowest frame this driver asks for, and some */

struct lga_fe_input {
	uint16_t width, height;
	uint8_t link;                           /* not looked at when generated */
	bool generated;
	uint32_t gap_frame, gap_line;           /* for the frames the receiver makes up when a sensor fails */
};

struct lga_fe_output {
	uint64_t address, record;               /* physical */
	uint32_t stride;
	uint16_t x, y, width, height;           /* the part of the picture that is stored */
	uint64_t number;                        /* comes back in the record */
};

static inline uint32_t
lga_fe_s_rd(struct lga_fe *fe, unsigned stream, uint32_t reg)
{
	return fe->rd(fe->ctx, LGA_FE_STREAM(stream) + reg);
}

static inline void
lga_fe_s_wr(struct lga_fe *fe, unsigned stream, uint32_t reg, uint32_t value)
{
	lga_fe_put(fe, LGA_FE_STREAM(stream) + reg, value);
}

/* what is reported, read and cleared; the errors apart */
static inline uint32_t
lga_fe_stream_news(struct lga_fe *fe, unsigned stream, uint32_t *errors)
{
	uint32_t news = lga_fe_s_rd(fe, stream, LGA_FE_S_NEWS), bad = lga_fe_s_rd(fe, stream, LGA_FE_S_ERRORS);
	if (news != 0) {
		lga_fe_s_wr(fe, stream, LGA_FE_S_NEWS, news);
	}
	if (bad != 0) {
		lga_fe_s_wr(fe, stream, LGA_FE_S_ERRORS, bad);
	}
	*errors = bad;
	return news & LGA_FE_NEWS;
}

static inline const char *
lga_fe_stream_set(struct lga_fe *fe, unsigned stream, const struct lga_fe_input *in)
{
	uint32_t old;
	if (stream >= LGA_FE_STREAMS || in->width == 0 || in->height == 0 || (in->width & 1) != 0 || in->link > 7) {
		return "no such stream or size of the cameras' receiver";
	}
	lga_fe_s_wr(fe, stream, LGA_FE_S_TAKES, LGA_FE_RAW10 << 8);
	lga_fe_put(fe, LGA_FE_COUNT_AGAIN, 1u << stream);
	lga_fe_s_wr(fe, stream, LGA_FE_S_GAP_FRAME, in->gap_frame);
	lga_fe_s_wr(fe, stream, LGA_FE_S_GAP_LINE, in->gap_line);
	lga_fe_s_wr(fe, stream, LGA_FE_S_TELL_START, 1);
	lga_fe_s_wr(fe, stream, LGA_FE_S_TELL_END, 1);
	lga_fe_s_wr(fe, stream, LGA_FE_S_TELL_WRITTEN, 1);
	lga_fe_s_wr(fe, stream, LGA_FE_S_TELL_DONE, 1);
	lga_fe_s_wr(fe, stream, LGA_FE_S_SOURCE, LGA_FE_KIND_RAW10 << 8 | (in->generated ? LGA_FE_GENERATED : (uint32_t)in->link << 24));
	lga_fe_s_wr(fe, stream, LGA_FE_S_BATCH, 0);
	lga_fe_s_wr(fe, stream, LGA_FE_S_SIZE, in->width | (uint32_t)in->height << 16);
	lga_fe_s_wr(fe, stream, LGA_FE_S_WANTED, LGA_FE_NEWS);
	(void)lga_fe_stream_news(fe, stream, &old);
	lga_fe_s_wr(fe, stream, LGA_FE_S_ALLOWED, 1);
	return NULL;
}

/* NULL when the hardware could store that, whatever is asked of it; `in` is what the sensor sends */
static inline const char *
lga_fe_output_fits(const struct lga_fe_input *in, const struct lga_fe_output *out)
{
	const uint64_t bytes = (uint64_t)out->stride * out->height;
	if (out->width == 0 || out->height == 0 || ((out->x | out->y | out->width) & 1) != 0 ||
	    (uint32_t)out->x + out->width > in->width || (uint32_t)out->y + out->height > in->height) {
		return "that part of the picture is not in it";
	}
	if (out->stride % LGA_FE_ALIGN != 0 || out->stride < out->width * 2u) {
		return "a line of the picture does not fit its place";
	}
	if (out->address == 0 || out->address % LGA_FE_ALIGN != 0 || out->address + bytes > LGA_FE_MOST_ADDRESS ||
	    out->record == 0 || out->record % LGA_FE_RECORD_BYTES != 0 || out->record + LGA_FE_RECORD_BYTES > LGA_FE_MOST_ADDRESS) {
		return "the receiver cannot reach that memory";
	}
	return NULL;
}

static inline const char *
lga_fe_stream_arm(struct lga_fe *fe, unsigned stream, const struct lga_fe_input *in, const struct lga_fe_output *out)
{
	const char *why = lga_fe_output_fits(in, out);
	const bool whole = out->x == 0 && out->y == 0 && out->width == in->width && out->height == in->height;
	if (why != NULL) {
		return why;
	}
	lga_fe_s_wr(fe, stream, LGA_FE_S_STRIDE, out->stride);
	lga_fe_s_wr(fe, stream, LGA_FE_S_FORMAT, LGA_FE_FORMAT_16);
	if (!whole) {
		lga_fe_s_wr(fe, stream, LGA_FE_S_CROP_SIZE, out->width | (uint32_t)out->height << 16);
		lga_fe_s_wr(fe, stream, LGA_FE_S_CROP_AT, out->x | (uint32_t)out->y << 16);
	}
	lga_fe_s_wr(fe, stream, LGA_FE_S_CROP, whole ? 0 : 1);
	lga_fe_s_wr(fe, stream, LGA_FE_S_WRITE, 1);
	lga_fe_s_wr(fe, stream, LGA_FE_S_ADDRESS, (uint32_t)out->address);
	lga_fe_s_wr(fe, stream, LGA_FE_S_ADDRESS + 4, (uint32_t)(out->address >> 32));
	lga_fe_s_wr(fe, stream, LGA_FE_S_NUMBER, (uint32_t)out->number);
	lga_fe_s_wr(fe, stream, LGA_FE_S_NUMBER + 4, (uint32_t)(out->number >> 32));
	lga_fe_s_wr(fe, stream, LGA_FE_S_RECORD, (uint32_t)out->record);
	lga_fe_s_wr(fe, stream, LGA_FE_S_RECORD + 4, (uint32_t)(out->record >> 32));
	lga_fe_s_wr(fe, stream, LGA_FE_S_READY, 1);             /* last: it takes the others with it */
	return NULL;
}

static inline void
lga_fe_stream_on(struct lga_fe *fe, unsigned stream)
{
	lga_fe_put(fe, LGA_FE_ON, 1u << stream);
}

static inline const char *
lga_fe_stream_off(struct lga_fe *fe, unsigned stream)
{
	const char *why = NULL;
	lga_fe_s_wr(fe, stream, LGA_FE_S_READY, 0);
	/* the frame under way ends by itself; one whose sensor stopped in the middle has to be given up */
	if (!lga_fe_becomes(fe, LGA_FE_STREAM(stream) + LGA_FE_S_WRITER_BUSY, ~0u, 0, LGA_FE_LAST_FRAME_MS)) {
		lga_fe_put(fe, LGA_FE_ABORT, 1u << stream);
		if (!lga_fe_becomes(fe, LGA_FE_STREAM(stream) + LGA_FE_S_ABORTED, 1, 1, LGA_FE_LAST_FRAME_MS)) {
			why = "the receiver's writer did not stop";
		}
		lga_fe_s_wr(fe, stream, LGA_FE_S_ABORTED, 1);
	}
	lga_fe_s_wr(fe, stream, LGA_FE_S_ALLOWED, 0);
	lga_fe_put(fe, LGA_FE_OFF, 1u << stream);
	return why;
}

/* the picture generator: one flat colour for each of the four places of the sensor's 2x2 pattern, ten bits of fourteen */
static inline void
lga_fe_picture_set(struct lga_fe *fe, unsigned stream, const struct lga_fe_input *in, const uint16_t colour[4])
{
	const uint32_t t = LGA_FE_PICTURE(stream);
	lga_fe_put(fe, t + 0x00, in->width | (uint32_t)in->height << 16);
	lga_fe_put(fe, t + 0x1c, 0);                            /* pattern 0: taken to be the flat one */
	lga_fe_put(fe, t + 0x0c, colour[0] | (uint32_t)colour[1] << 16);
	lga_fe_put(fe, t + 0x10, colour[2] | (uint32_t)colour[3] << 16);
	lga_fe_put(fe, t + 0x04, in->gap_frame);
	lga_fe_put(fe, t + 0x08, in->gap_line);
}

static inline void
lga_fe_picture_run(struct lga_fe *fe, unsigned stream, bool on)
{
	const uint32_t others = fe->rd(fe->ctx, LGA_FE_PICTURES) & ~(1u << stream);
	lga_fe_put(fe, LGA_FE_PICTURES, others | (on ? 1u << stream : 0));
}

#endif /* _HAKIOS_LGA_FE_STREAM_H_ */
