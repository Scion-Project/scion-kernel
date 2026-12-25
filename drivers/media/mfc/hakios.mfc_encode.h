// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/mfc/hakios.mfc_encode.h: one H.264 encode session with the Exynos video codec block's firmware, as plain
 * C over the callbacks of hakios.mfc_session.h. The iOS 27 fork's bsd/dev/hakios.mfc_enc.h gives it the block;
 * tools/mfc-encode-test.sh gives it a model of the firmware.
 *
 * From danstronics' hakios.mfc_enc.h (https://github.com/danstronics/ios27-s9plus-exynos, 25 December 2026), who worked the
 * order of the commands and the values out on a Galaxy S9+: 1280x720 at 30 pictures a second. The registers and what they
 * mean are those of Samsung's public s5p_mfc_regs_v10.h and its predecessors, read as documentation.
 *
 * An encode session, unlike a decode session, needs nothing of its client's memory: the pictures are copied in, the stream is
 * copied out, and everything the block touches lies in the piece of its own window the session was given:
 *
 *   context | stream | the picture, luma then chroma | the firmware's scratch | reference pictures: luma, chroma, motion each
 *
 * mfc_encode_bytes() says how large that piece must be. The firmware says at the header how many reference pictures and how
 * much scratch it wants; what does not fit is refused then (ENOMEM), and nothing is ever placed outside [base, base + bytes).
 * A session is one client's and single-threaded, as a decode session is; the driver holds its lock around every call.
 */
#ifndef HAKIOS_MFC_ENCODE_H
#define HAKIOS_MFC_ENCODE_H

#include "hakios.mfc_session.h"

#define MFC_FW_CODEC_H264_ENC   20

/* register offsets */
#define MFC_R_E_WIDTH           0xF770
#define MFC_R_E_HEIGHT          0xF774
#define MFC_R_E_CROP_WIDTH      0xF778
#define MFC_R_E_CROP_HEIGHT     0xF77C
#define MFC_R_E_PROFILE         0xF788  /* level << 8 | profile */
#define MFC_R_E_VIDEO_SIGNAL    0xF7C4  /* the VUI's colour description */
#define MFC_R_E_NUM_DPB         0xF890  /* out, at the header: reference pictures */
#define MFC_R_E_MIN_SCRATCH     0xF894  /* out, at the header */
#define MFC_R_E_LUMA_DPB0       0xF8C0
#define MFC_R_E_CHROMA_DPB0     0xF904
#define MFC_R_E_ME_BUFFER0      0xF948
#define MFC_R_E_SCRATCH_ADDR    0xF98C
#define MFC_R_E_SCRATCH_SIZE    0xF990
#define MFC_R_E_TMV_BUFFER0     0xF994
#define MFC_R_E_TMV_BUFFER1     0xF998
#define MFC_R_E_SOURCE_FIRST    0xF9E0
#define MFC_R_E_SOURCE_SECOND   0xF9E4
#define MFC_R_E_SOURCE_THIRD    0xF9E8
#define MFC_R_E_FIRST_STRIDE    0xF9EC
#define MFC_R_E_SECOND_STRIDE   0xF9F0
#define MFC_R_E_THIRD_STRIDE    0xF9F4
#define MFC_R_E_STREAM_ADDR     0xF9F8
#define MFC_R_E_STREAM_SIZE     0xF9FC
#define MFC_R_E_PARAM_CHANGE    0xFA04
#define MFC_R_E_GOP             0xFA0C
#define MFC_R_E_INSERTION       0xFA1C  /* 1: this picture is an IDR picture */
#define MFC_R_E_FRAME_RATE      0xFA20
#define MFC_R_E_BIT_RATE        0xFA24
#define MFC_R_E_PICTURE_TAG     0xFA30
#define MFC_R_E_STREAM_OFFSET   0xFA58
#define MFC_R_E_SLICE_ARGUMENT  0xFA5C
#define MFC_R_E_BYTES           0xFA80  /* out */
#define MFC_R_E_SLICE_TYPE      0xFA84  /* out: MFC_ENCODE_* */
#define MFC_R_E_H264_OPTIONS    0xFB54

#define MFC_ENCODE_CONTEXT      0x19000u        /* the firmware's memory of the instance */
#define MFC_ENCODE_STREAM       (2u << 20)      /* the most bytes one picture's stream may be */
#define MFC_ENCODE_SCRATCH      (3u << 20)      /* room counted for the firmware's scratch before it has said its size */
#define MFC_ENCODE_HEADER_MAX   256u            /* the parameter sets */
#define MFC_ENCODE_MAX_DPB      16u             /* the registers there are */
#define MFC_ENCODE_DPB          3u              /* and the pictures counted before the firmware has said how many */
#define MFC_ENCODE_MIN_RATE     10000u
#define MFC_ENCODE_MAX_RATE     100000000u

/* what a picture came out as */
#define MFC_ENCODE_NOTHING      0u
#define MFC_ENCODE_I            1u              /* always an IDR picture here */
#define MFC_ENCODE_P            2u
#define MFC_ENCODE_SKIPPED      4u

struct mfc_encode_parameters {
	uint32_t width, height;         /* even; at most 8160 macroblocks and 1920 either way: 1080p, on its side or upright */
	uint32_t fps, bitrate;
	uint32_t gop;                   /* pictures from one IDR picture to the next, 1 to 65535; 0: only the first */
	uint32_t profile;               /* 0 baseline, 1 main, 2 high */
	uint32_t level;                 /* 31, 40...; 0: chosen from the size and the rate */
	uint32_t signal;                /* 0, or 1 << 31 | full range << 25 | 1 << 24 | primaries << 16 | transfer << 8 | matrix */
};

struct mfc_encode {
	enum mfc_session_state state;   /* CLOSED, OPEN, RUNNING or DEAD */
	uint32_t inst;
	uint32_t base, end, at;         /* this session's memory, and the next free byte of it */
	uint32_t width, height, stride;
	uint32_t stream_at, y_at, uv_at;
	uint32_t header_bytes;          /* at stream_at after mfc_encode_open, until the first picture */
	uint32_t dpbs, scratch;         /* what the firmware asked for */
	uint32_t bitrate, tag, error_code;
};

struct mfc_encode_result {
	uint32_t bytes;                 /* at stream_at, Annex B */
	uint32_t type;                  /* MFC_ENCODE_* */
};

static inline bool
mfc_encode_rate_sane(uint32_t bitrate)
{
	return bitrate >= MFC_ENCODE_MIN_RATE && bitrate <= MFC_ENCODE_MAX_RATE;
}

/* even, at most 1080p, on its side or upright (the encoder of the camera's library asks this too, before it takes a session) */
static inline bool
mfc_encode_size_taken(uint32_t width, uint32_t height)
{
	return width >= 64 && height >= 64 && width <= 1920 && height <= 1920 && ((width | height) & 1) == 0 &&
	    ((width + 15) / 16) * ((height + 15) / 16) <= 8160;
}

static inline bool
mfc_encode_takes(const struct mfc_encode_parameters *p)
{
	return mfc_encode_size_taken(p->width, p->height) && p->fps >= 1 && p->fps <= 240 && mfc_encode_rate_sane(p->bitrate) &&
	    p->profile <= 2 && p->level <= 51 && p->gop <= 0xffff;
}

/* one reference picture's three pieces; the block writes a few bytes past a plane's last row, hence the 64 */
static inline uint32_t
mfc_encode_luma_bytes(uint32_t width, uint32_t height)
{
	return (uint32_t)(MFC_ROUND_UP(MFC_ROUND_UP(width, 64) * MFC_ROUND_UP(height, 32) + 64, 64));
}

static inline uint32_t
mfc_encode_chroma_bytes(uint32_t width, uint32_t height)
{
	return (uint32_t)(MFC_ROUND_UP(MFC_ROUND_UP(width, 64) * MFC_ROUND_UP(height, 32) / 2 + 64, 64));
}

static inline uint32_t
mfc_encode_motion_bytes(uint32_t width, uint32_t height)
{
	const uint32_t mw = (width + 15) / 16, mh = (height + 15) / 16;

	return (uint32_t)MFC_ROUND_UP((mw + 3) * (mh + 3) * 8 + (mw * mh + 63) / 64 * 32 + (mh * 64 + 2304) * (mw + 7) / 8, 256);
}

/* the client's picture as it is copied in: a row's bytes, and the luma rows (chroma has half) */
static inline uint32_t
mfc_encode_stride(uint32_t width)
{
	return (uint32_t)MFC_ROUND_UP(width, 64);
}

static inline uint32_t
mfc_encode_picture_bytes(uint32_t width, uint32_t height)
{
	return mfc_encode_stride(width) * (uint32_t)MFC_ROUND_UP(height, 16) / 2 * 3;
}

/* the memory a session of these parameters is to be given, in megabytes' steps */
static inline uint32_t
mfc_encode_bytes(const struct mfc_encode_parameters *p)
{
	const uint32_t reference = mfc_encode_luma_bytes(p->width, p->height) + mfc_encode_chroma_bytes(p->width, p->height) +
	    mfc_encode_motion_bytes(p->width, p->height);

	return (uint32_t)MFC_ROUND_UP(MFC_ENCODE_CONTEXT + MFC_ENCODE_STREAM + mfc_encode_picture_bytes(p->width, p->height) + MFC_ENCODE_SCRATCH +
	    MFC_ENCODE_DPB * (reference + 3 * 4096) + 2 * 4096, 1u << 20);
}

static inline uint32_t
mfc_encode_level(const struct mfc_encode_parameters *p)
{
	const uint32_t macroblocks = ((p->width + 15) / 16) * ((p->height + 15) / 16);

	if (p->level != 0) {
		return p->level;
	}
	if (macroblocks <= 3600) {
		return macroblocks * p->fps <= 108000 ? 31 : 32;
	}
	return macroblocks * p->fps <= 245760 ? 40 : 42;
}

/* the next `bytes` of the session's memory on a page, 0 when there is no room */
static inline uint32_t
mfc_encode_take(struct mfc_encode *s, uint32_t bytes)
{
	const uint64_t at = MFC_ROUND_UP((uint64_t)s->at, 4096);

	if (at > s->end || bytes > s->end - at) {
		return 0;
	}
	s->at = (uint32_t)at + bytes;
	return (uint32_t)at;
}

/* one command and its answer. 0; EBADMSG (refused, the session lives); EIO (dead). */
static inline int
mfc_encode_command(struct mfc_encode *s, const struct mfc_io *io, uint32_t command, uint32_t want, bool patient)
{
	uint32_t error = 0, answer;

	io->wr(io->ctx, MFC_R_INSTANCE_ID, s->inst);
	io->wr(io->ctx, MFC_R_RISC2HOST_CMD, 0);
	io->wr(io->ctx, MFC_R_HOST2RISC_CMD, command);
	io->wr(io->ctx, MFC_R_HOST2RISC_INT, 1);
	answer = io->answer(io->ctx, MFC_ANSWER_MS, patient, &error);
	s->error_code = error;
	if (answer == want) {
		return 0;
	}
	if (answer == MFC_R2H_ERR) {
		return EBADMSG;
	}
	s->state = MFC_S_DEAD;
	return EIO;
}

static inline void
mfc_encode_write_parameters(const struct mfc_encode_parameters *p, const struct mfc_io *io)
{
	/* what no client chooses. Without a word: off, or nothing of the kind */
	static const struct { uint16_t reg; uint32_t value; } fixed[] = {
		{ 0xF780, 0 }, { 0xF784, 0 }, { 0xF7AC, 0 }, { 0xF7B0, 0 },
		{ 0xF7B4, 0x100 }, { 0xF7B8, 0x100 },                   /* how far motion is searched, across and down */
		{ 0xF7C0, 0 }, { 0xF78C, 0 }, { 0xF790, 0 },
		{ 0xFA04, 0 }, { 0xFA08, 0 }, { 0xFA10, 0 }, { 0xFA14, 0 }, { 0xFA18, 0 }, { 0xFA1C, 0 }, { 0xFA00, 0 },
		{ 0xFA2C, 0x3FD00 }, { 0xFA30, 0 }, { 0xFA34, 0 }, { 0xFA38, 0x2710 }, { 0xFA3C, 0x3E8 }, { 0xFA40, 0 }, { 0xFA44, 0 },
		{ 0xFA60, 0 }, { 0xFB4C, 0 }, { 0xFB50, 0 }, { 0xFB58, 0 }, { 0xFB5C, 0 }, { 0xFB60, 0 }, { 0xFB64, 0 }, { 0xFB6C, 0 },
		{ 0xFBA8, 0 }, { 0xFBAC, 0x78 },
		{ 0xFBB0, 0 }, { 0xFBB4, 0 }, { 0xFBB8, 0 }, { 0xFBBC, 0 }, { 0xFBC0, 0 }, { 0xFBC4, 0 }, { 0xFBC8, 0 },
		{ 0xF79C, 44u << 8 | 12 },                              /* an I picture's QP: at most 44, at least 12 */
		{ 0xF7A0, 44u << 24 | 12u << 16 | 46u << 8 | 12 },      /* B's and P's */
		{ 0xF794, 28u << 16 | 28u << 8 | 26 },                  /* where B, P and I start */
		{ 0xF798, 0x4000 | 3u << 8 | 26 },                      /* rate control by picture and by macroblock */
		{ 0xF7A4, 0x12 },                                       /* a variable rate */
	};

	for (uint32_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++) {
		io->wr(io->ctx, fixed[i].reg, fixed[i].value);
	}
	io->wr(io->ctx, MFC_R_E_WIDTH, p->width);
	io->wr(io->ctx, MFC_R_E_HEIGHT, p->height);
	io->wr(io->ctx, MFC_R_E_CROP_WIDTH, p->width);
	io->wr(io->ctx, MFC_R_E_CROP_HEIGHT, p->height);
	io->wr(io->ctx, MFC_R_PIXEL_FORMAT, 0);                         /* two planes, Cb first */
	io->wr(io->ctx, MFC_R_E_PROFILE, mfc_encode_level(p) << 8 | p->profile);
	io->wr(io->ctx, MFC_R_E_VIDEO_SIGNAL, p->signal);
	io->wr(io->ctx, MFC_R_E_GOP, 1u << 19 | p->gop);                /* bit 19: each I picture is an IDR picture; no B pictures */
	io->wr(io->ctx, MFC_R_E_SLICE_ARGUMENT, 0);
	io->wr(io->ctx, MFC_R_E_FRAME_RATE, p->fps << 16 | 1);
	io->wr(io->ctx, MFC_R_E_BIT_RATE, p->bitrate);
	/* CABAC above baseline, the 8x8 transform for high, constrained for baseline */
	io->wr(io->ctx, MFC_R_E_H264_OPTIONS, (p->profile != 0) | (p->profile == 2 ? 3u << 12 : 0) | (p->profile == 0 ? 1u << 26 : 0));
}

static inline void
mfc_encode_give_stream(const struct mfc_encode *s, const struct mfc_io *io)
{
	io->wr(io->ctx, MFC_R_E_STREAM_ADDR, s->stream_at);
	io->wr(io->ctx, MFC_R_E_STREAM_SIZE, MFC_ENCODE_STREAM);
	io->wr(io->ctx, MFC_R_E_STREAM_OFFSET, 0);
}

/* the session over. 0, or EIO when the block would not close it (dead) */
static inline int
mfc_encode_close(struct mfc_encode *s, const struct mfc_io *io)
{
	if (s->state == MFC_S_CLOSED || s->state == MFC_S_DEAD) {
		return s->state == MFC_S_DEAD ? EIO : 0;
	}
	if (mfc_encode_command(s, io, MFC_H2R_CLOSE_INSTANCE, MFC_R2H_CLOSE_INSTANCE, false) != 0) {
		s->state = MFC_S_DEAD;          /* a close the firmware refuses: the instance and its memory are the block's */
		return EIO;
	}
	s->state = MFC_S_CLOSED;
	return 0;
}

/* the reference pictures and the scratch, as the firmware asked for them at the header */
static inline int
mfc_encode_give_references(struct mfc_encode *s, const struct mfc_io *io)
{
	const uint32_t luma = mfc_encode_luma_bytes(s->width, s->height), chroma = mfc_encode_chroma_bytes(s->width, s->height),
	    motion = mfc_encode_motion_bytes(s->width, s->height);
	uint32_t at = mfc_encode_take(s, s->scratch);

	if (at == 0) {
		return ENOMEM;
	}
	io->wr(io->ctx, MFC_R_E_SCRATCH_ADDR, at);
	io->wr(io->ctx, MFC_R_E_SCRATCH_SIZE, s->scratch);
	for (uint32_t i = 0; i < s->dpbs; i++) {
		const uint32_t y = mfc_encode_take(s, luma), uv = mfc_encode_take(s, chroma), mv = mfc_encode_take(s, motion);

		if (y == 0 || uv == 0 || mv == 0) {
			return ENOMEM;
		}
		io->wr(io->ctx, MFC_R_E_LUMA_DPB0 + 4 * i, y);
		io->wr(io->ctx, MFC_R_E_CHROMA_DPB0 + 4 * i, uv);
		io->wr(io->ctx, MFC_R_E_ME_BUFFER0 + 4 * i, mv);
	}
	/* the two buffers of HEVC's motion vectors: H.264 leaves them alone, and what they point at is a page of nobody's */
	if ((at = mfc_encode_take(s, 4096)) == 0) {
		return ENOMEM;
	}
	io->wr(io->ctx, MFC_R_E_TMV_BUFFER0, at);
	io->wr(io->ctx, MFC_R_E_TMV_BUFFER1, at);
	return mfc_encode_command(s, io, MFC_H2R_INIT_BUFFERS, MFC_R2H_INIT_BUFFERS, false);
}

/*
 * A session on [base, base + bytes) of the block's memory. 0: the parameter sets are s->header_bytes at s->stream_at, and
 * pictures may be encoded. EINVAL: parameters not taken; EBUSY: a session is open; ENOMEM: more is wanted than there is;
 * EBADMSG: the firmware refused, or said what cannot be; EIO: dead. Nothing is left open after an error.
 */
static inline int
mfc_encode_open(struct mfc_encode *s, const struct mfc_io *io, const struct mfc_encode_parameters *p, uint32_t base, uint32_t bytes)
{
	uint32_t context, picture;
	int e;

	if (s->state == MFC_S_DEAD) {
		return EIO;
	}
	if (s->state != MFC_S_CLOSED) {
		return EBUSY;
	}
	if (!mfc_encode_takes(p) || base == 0 || (base & 0xfff) != 0 || bytes > 0xffffffffu - base) {
		return EINVAL;
	}
	*s = (struct mfc_encode){ .state = MFC_S_CLOSED, .base = base, .end = base + bytes, .at = base, .width = p->width, .height = p->height,
		.stride = mfc_encode_stride(p->width), .bitrate = p->bitrate };
	context = mfc_encode_take(s, MFC_ENCODE_CONTEXT);
	s->stream_at = mfc_encode_take(s, MFC_ENCODE_STREAM);
	picture = mfc_encode_take(s, mfc_encode_picture_bytes(p->width, p->height));
	if (context == 0 || s->stream_at == 0 || picture == 0) {
		return ENOMEM;
	}
	s->y_at = picture;
	s->uv_at = picture + s->stride * (uint32_t)MFC_ROUND_UP(p->height, 16);
	io->clear(io->ctx, context, MFC_ENCODE_CONTEXT);
	io->wr(io->ctx, MFC_R_CODEC_TYPE, MFC_FW_CODEC_H264_ENC);
	io->wr(io->ctx, MFC_R_CONTEXT_MEM_ADDR, context);
	io->wr(io->ctx, MFC_R_CONTEXT_MEM_SIZE, MFC_ENCODE_CONTEXT);
	io->wr(io->ctx, MFC_R_D_CRC_CTRL, 0);
	if ((e = mfc_encode_command(s, io, MFC_H2R_OPEN_INSTANCE, MFC_R2H_OPEN_INSTANCE, false)) != 0) {
		return e;
	}
	s->inst = io->rd(io->ctx, MFC_R_RET_INSTANCE_ID);
	s->state = MFC_S_OPEN;
	mfc_encode_write_parameters(p, io);
	mfc_encode_give_stream(s, io);
	e = mfc_encode_command(s, io, MFC_H2R_SEQ_HEADER, MFC_R2H_SEQ_DONE, false);
	if (e == 0) {
		s->header_bytes = io->rd(io->ctx, MFC_R_E_BYTES);
		s->dpbs = io->rd(io->ctx, MFC_R_E_NUM_DPB);
		s->scratch = io->rd(io->ctx, MFC_R_E_MIN_SCRATCH);
		if (s->header_bytes == 0 || s->header_bytes > MFC_ENCODE_HEADER_MAX || s->dpbs == 0 || s->dpbs > MFC_ENCODE_MAX_DPB ||
		    s->scratch > (16u << 20)) {
			e = EBADMSG;
		} else {
			s->scratch = (uint32_t)MFC_ROUND_UP(s->scratch, 256);
			e = mfc_encode_give_references(s, io);
		}
	}
	if (e == 0) {
		s->state = MFC_S_RUNNING;
		return 0;
	}
	return mfc_encode_close(s, io) != 0 ? EIO : e;
}

/*
 * The picture at s->y_at and s->uv_at (s->stride bytes a row) encoded; `bitrate` from here on when it is one, else as it was.
 * 0 with *r filled; ENXIO: no session; EBADMSG: the firmware refused this picture; EIO: dead.
 */
static inline int
mfc_encode_picture(struct mfc_encode *s, const struct mfc_io *io, bool idr, uint32_t bitrate, struct mfc_encode_result *r)
{
	bool change = mfc_encode_rate_sane(bitrate) && bitrate != s->bitrate;
	int e;

	*r = (struct mfc_encode_result){ 0, MFC_ENCODE_NOTHING };
	if (s->state != MFC_S_RUNNING) {
		return s->state == MFC_S_DEAD ? EIO : ENXIO;
	}
	io->wr(io->ctx, MFC_R_E_SOURCE_FIRST, s->y_at);
	io->wr(io->ctx, MFC_R_E_SOURCE_SECOND, s->uv_at);
	io->wr(io->ctx, MFC_R_E_SOURCE_THIRD, 0);
	io->wr(io->ctx, MFC_R_E_FIRST_STRIDE, s->stride);
	io->wr(io->ctx, MFC_R_E_SECOND_STRIDE, s->stride);
	io->wr(io->ctx, MFC_R_E_THIRD_STRIDE, 0);
	mfc_encode_give_stream(s, io);
	io->wr(io->ctx, MFC_R_E_PICTURE_TAG, ++s->tag);
	io->wr(io->ctx, MFC_R_E_INSERTION, idr ? 1 : 0);
	if (change) {
		s->bitrate = bitrate;
		io->wr(io->ctx, MFC_R_E_BIT_RATE, bitrate);
	}
	io->wr(io->ctx, MFC_R_E_PARAM_CHANGE, change ? 1u << 2 : 0);
	if ((e = mfc_encode_command(s, io, MFC_H2R_NAL_START, MFC_R2H_FRAME_DONE, true)) != 0) {
		return e;
	}
	r->bytes = io->rd(io->ctx, MFC_R_E_BYTES);
	r->type = io->rd(io->ctx, MFC_R_E_SLICE_TYPE);
	if (r->bytes > MFC_ENCODE_STREAM) {     /* more than it was given: not a length */
		s->state = MFC_S_DEAD;
		*r = (struct mfc_encode_result){ 0, MFC_ENCODE_NOTHING };
		return EIO;
	}
	return 0;
}

#endif
