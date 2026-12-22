// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/codec/hakios.vcodec.h: one interface to a hardware video codec, whichever phone it is in. Two blocks
 * are written to it: the Exynos 9810's MFC (drivers/media/mfc/hakios.mfc_vcodec.h) and the Chips&Media Wave6 of the
 * Tensor G5 (drivers/media/wave6/hakios.wave6_dec.h, hakios.wave6_enc.h). What faces iOS asks a decoder or an encoder
 * for what is here and does not know which block does it; what a block can do is a table of its own (struct
 * vcodec_caps), not an `if` on the phone. Plain C, no allocation, no I/O (tools/vcodec-test.sh).
 *
 * The rules a block keeps:
 *   - Clear streams only. There is no protected path in this interface, and none is to be added.
 *   - One access unit in, at most one picture out, one call at a time: the caller holds the block's lock.
 *   - Pictures live in the client's surfaces, two planes (NV12, or P010 for ten bits). A frame a block still holds is
 *     refused when it is given again (VCODEC_E_BUSY); what comes back as shown is the client's again.
 *   - Never a broken picture unmarked: `damaged` says the client is to drop the picture. After an error that is so until
 *     the next sync frame.
 *   - A stream that changes size ends the session (VCODEC_E_RESIZED): the client closes it and opens another. So does
 *     the S9's firmware, and one rule for both is worth more than one block's shortcut.
 */
#ifndef HAKIOS_VCODEC_H
#define HAKIOS_VCODEC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum vcodec_codec { VCODEC_H264 = 0, VCODEC_HEVC, VCODEC_VP9, VCODEC_AV1, VCODEC_CODECS };

enum vcodec_format {
	VCODEC_NV12 = 0,        /* 4:2:0, 8 bits: luma, then U and V interleaved ('420v', '420f') */
	VCODEC_P010,            /* the same with ten bits at the top of 16 ('x420', 'xf20') */
	VCODEC_FORMATS
};

enum vcodec_err {
	VCODEC_OK = 0,
	VCODEC_E_ARG,           /* the caller's numbers cannot be */
	VCODEC_E_STATE,         /* not in this state of the session */
	VCODEC_E_NOTSUP,        /* not a thing this block does */
	VCODEC_E_NOMEM,         /* the session's memory does not hold it */
	VCODEC_E_TOOBIG,        /* more stream than the session's buffer: not decoded, and what follows is marked damaged */
	VCODEC_E_BUSY,          /* the block still holds that frame */
	VCODEC_E_FULL,          /* the block holds as many frames as it can */
	VCODEC_E_STREAM,        /* the block refuses the access unit; the session goes on */
	VCODEC_E_RESIZED,       /* the stream changed size: only a close is left */
	VCODEC_E_BROKEN,        /* the session is not understood any more: only a close is left */
	VCODEC_E_DEAD,          /* the block does not answer: its frames may still be written to and are not to be freed */
	VCODEC_ERRS
};

static inline const char *
vcodec_err_name(int e)
{
	static const char *const names[VCODEC_ERRS] = {
		"done", "arguments that cannot be", "not in this state", "not a thing this block does", "it does not fit the memory",
		"an access unit larger than the stream buffer", "the block still holds that frame", "every frame is held",
		"the block refuses the stream", "the stream changed size", "an answer that is not understood", "the block does not answer",
	};

	return e >= 0 && e < VCODEC_ERRS ? names[e] : "?";
}

/* ---- what a block can do ---- */

struct vcodec_cap {
	uint8_t codec;                  /* enum vcodec_codec */
	bool encode;
	uint8_t formats;                /* 1 << enum vcodec_format */
	uint16_t min_width, min_height, max_width, max_height;
};

struct vcodec_caps {
	const char *block;
	const struct vcodec_cap *rows;
	size_t count;
};

/* the row that takes this, or NULL; *why (when not NULL) says what stood in the way, the last thing that did */
static inline const struct vcodec_cap *
vcodec_cap_find(const struct vcodec_caps *caps, uint32_t codec, bool encode, uint32_t format, uint32_t width, uint32_t height,
    const char **why)
{
	const char *reason = "the block does not have this codec";

	for (size_t i = 0; i < caps->count; i++) {
		const struct vcodec_cap *c = &caps->rows[i];

		if (c->codec != codec || c->encode != encode) {
			continue;
		}
		if (format >= VCODEC_FORMATS || !(c->formats & (1u << format))) {
			reason = "the block does not have this pixel format";
			continue;
		}
		if (width < c->min_width || height < c->min_height || width > c->max_width || height > c->max_height) {
			reason = "the block does not take a picture of this size";
			continue;
		}
		return c;
	}
	if (why != NULL) {
		*why = reason;
	}
	return NULL;
}

/* ---- a picture's place in a surface ---- */

struct vcodec_layout {
	uint32_t stride;                /* bytes from one row to the next, both planes */
	uint32_t rows;                  /* luma rows; the second plane has half as many */
	uint32_t y_bytes, uv_bytes;
};

/*
 * The two planes of a width x height picture, rows padded to stride_align bytes and the luma plane to row_align rows
 * (powers of two, row_align even). False when a number is 0 or past what 32 bits hold.
 */
static inline bool
vcodec_layout_of(uint32_t format, uint32_t width, uint32_t height, uint32_t stride_align, uint32_t row_align, struct vcodec_layout *out)
{
	uint64_t stride, rows;

	if (format >= VCODEC_FORMATS || width == 0 || height == 0 || width > 16384 || height > 16384 || stride_align == 0 ||
	    (stride_align & (stride_align - 1)) != 0 || row_align < 2 || (row_align & (row_align - 1)) != 0) {
		return false;
	}
	/* an odd width still has its last pair of chroma samples */
	stride = ((uint64_t)width + (width & 1)) * (format == VCODEC_P010 ? 2 : 1);
	stride = (stride + stride_align - 1) & ~((uint64_t)stride_align - 1);
	rows = ((uint64_t)height + row_align - 1) & ~((uint64_t)row_align - 1);
	if (stride * rows > 0x7fffffffu) {
		return false;
	}
	out->stride = (uint32_t)stride;
	out->rows = (uint32_t)rows;
	out->y_bytes = (uint32_t)(stride * rows);
	out->uv_bytes = (uint32_t)(stride * rows / 2);
	return true;
}

/* what a stream says of itself (hakios.vcodec_stream.h reads it) */
struct vcodec_info {
	uint32_t codec;
	uint32_t profile, level;        /* the standard's own numbers */
	uint32_t width, height;         /* coded */
	uint32_t shown_width, shown_height, crop_left, crop_top;
	uint32_t depth;                 /* bits a sample, the larger of luma's and chroma's */
	uint32_t chroma;                /* 0 grey, 1 4:2:0, 2 4:2:2, 3 4:4:4 */
	uint32_t interlaced;
	uint32_t frames;                /* decoded pictures the stream keeps, as far as it says; 0 when it does not */
};

/* the surface format for it, or VCODEC_FORMATS: none here holds it */
static inline uint32_t
vcodec_format_for(const struct vcodec_info *i)
{
	if (i->chroma != 1) {
		return VCODEC_FORMATS;
	}
	return i->depth == 8 ? VCODEC_NV12 : i->depth == 10 ? VCODEC_P010 : VCODEC_FORMATS;
}

/* ---- a decoder ---- */

struct vcodec_dec_config {
	uint32_t codec, format;
	uint64_t base, bytes;           /* the session's own memory, as the block addresses it */
	uint32_t stream_bytes;          /* of which the stream buffer */
	bool decode_order;              /* pictures as they are decoded, not as they are to be seen (VideoToolbox's way) */
};

/* what the block needs of the client once it knows the stream */
struct vcodec_need {
	uint32_t width, height;         /* coded */
	uint32_t crop_x, crop_y, crop_w, crop_h;
	uint32_t stride, rows;          /* a surface with rows of this many bytes and this many of them holds both planes */
	uint32_t y_bytes, uv_bytes;     /* the least each plane is */
	uint32_t frames;                /* how many frames the block may hold at a time */
};

#define VCODEC_SYNC     1u      /* the access unit leans on no earlier picture */
#define VCODEC_LAST     2u      /* no stream: give out what is left */

struct vcodec_shown {
	bool taken;             /* the block holds the frame that was given with this call */
	bool finished;          /* drained: nothing more will be shown */
	bool shown;             /* a picture is out: */
	bool damaged;           /* ... and is not to be shown after all */
	uint64_t y;             /* ... whose luma plane is here (0: damaged, and in no frame of the client's) */
	uint32_t tag;
};

struct vcodec_dec_ops {
	int (*open)(void *self, const struct vcodec_dec_config *config);
	/* where the next stream bytes go, and how many fit */
	uint32_t (*stream)(void *self, uint64_t *at);
	/* read the parameter sets put there; `probe` is what this side read of them (a block that disagrees refuses) */
	int (*header)(void *self, uint32_t bytes, const struct vcodec_info *probe, struct vcodec_need *need);
	/*
	 * One access unit into the frame at y and uv; with VCODEC_LAST no bytes, and a frame all the same (call until
	 * `finished`). *out is filled whatever the answer: an access unit that is refused may still push a picture out.
	 */
	int (*frame)(void *self, uint32_t bytes, uint32_t tag, uint32_t flags, uint64_t y, uint64_t uv, struct vcodec_shown *out);
	/* whether the frame at y is still the block's */
	bool (*holds)(void *self, uint64_t y);
	/* forget every picture and take the next sync frame; VCODEC_E_NOTSUP: this block cannot, close and open instead */
	int (*flush)(void *self);
	int (*close)(void *self);
	bool (*dead)(void *self);
};

struct vcodec_dec {
	const struct vcodec_caps *caps;
	const struct vcodec_dec_ops *ops;
	void *self;
};

/* ---- an encoder ---- */

enum vcodec_rate { VCODEC_RATE_QP = 0, VCODEC_RATE_VBR, VCODEC_RATE_CBR, VCODEC_RATES };

struct vcodec_enc_config {
	uint32_t codec, format;
	uint64_t base, bytes;           /* the session's own memory */
	uint32_t stream_bytes;          /* of which the buffer a picture's stream comes out in */
	uint32_t width, height;         /* as shown; even */
	uint32_t frame_rate;            /* whole frames a second */
	uint32_t rate;                  /* enum vcodec_rate */
	uint32_t bitrate, max_bitrate;  /* bits a second; max 0: none given */
	uint32_t buffer_ms;             /* the decoder's buffer, in milliseconds of stream */
	uint32_t qp;                    /* VCODEC_RATE_QP's */
	uint32_t min_qp, max_qp;
	uint32_t gop;                   /* pictures from one sync frame to the next; 0: only the first */
	uint32_t level;                 /* the level times ten; 0: the block's choice */
	bool full_range;
	uint8_t primaries, transfer, matrix;    /* ISO/IEC 23091-2's numbers; 2: not said */
};

/* NULL when a block with these capabilities may be given this, else what is wrong with it */
static inline const char *
vcodec_enc_config_wrong(const struct vcodec_caps *caps, const struct vcodec_enc_config *c)
{
	const char *why = NULL;

	if (vcodec_cap_find(caps, c->codec, true, c->format, c->width, c->height, &why) == NULL) {
		return why;
	}
	if ((c->width & 1) != 0 || (c->height & 1) != 0) {
		return "a 4:2:0 picture with an odd side";
	}
	if (c->frame_rate < 1 || c->frame_rate > 960) {
		return "a frame rate that cannot be";
	}
	if (c->rate >= VCODEC_RATES || c->min_qp > c->max_qp || c->max_qp > 51) {
		return "a rate control that cannot be";
	}
	if (c->rate == VCODEC_RATE_QP) {
		if (c->qp < c->min_qp || c->qp > c->max_qp) {
			return "a quantiser outside its own limits";
		}
	} else {
		if (c->bitrate <= c->frame_rate || c->bitrate > 1500000000u) {
			return "a bit rate that cannot be";
		}
		if (c->max_bitrate != 0 && (c->max_bitrate < c->bitrate || c->max_bitrate > 1500000000u)) {
			return "a largest bit rate below the bit rate";
		}
		if (c->buffer_ms < 10 || c->buffer_ms > 100000) {
			return "a decoder buffer that cannot be";
		}
	}
	if (c->level > 62) {
		return "a level no standard has";
	}
	return NULL;
}

/* what the block wants of a source picture */
struct vcodec_enc_need {
	uint32_t stride_align;          /* a source's rows, in bytes */
	uint32_t rows;                  /* luma rows it reads: the client pads to this */
	uint32_t sources;               /* source pictures it may hold at a time */
};

struct vcodec_source {
	uint64_t y, uv;
	uint32_t stride;
	uint32_t tag;
	bool sync;                      /* a sync frame here, whatever the pattern says */
};

struct vcodec_coded {
	bool finished;                  /* drained */
	bool dropped;                   /* rate control left this picture out: no stream for it */
	bool sync;
	uint32_t bytes;                 /* 0: nothing came out with this call */
	uint64_t at;                    /* where the stream is, in the session's memory */
	uint32_t tag;                   /* of the source it is of */
	uint32_t qp;                    /* its mean */
};

struct vcodec_enc_ops {
	int (*open)(void *self, const struct vcodec_enc_config *config, struct vcodec_enc_need *need);
	/* one picture; NULL: no more, give out what is left */
	int (*frame)(void *self, const struct vcodec_source *source, struct vcodec_coded *out);
	int (*set_rate)(void *self, uint32_t bitrate);
	int (*close)(void *self);
	bool (*dead)(void *self);
};

struct vcodec_enc {
	const struct vcodec_caps *caps;
	const struct vcodec_enc_ops *ops;
	void *self;
};

#endif /* HAKIOS_VCODEC_H */
