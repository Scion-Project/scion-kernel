// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/codec/hakios.vcodec_stream.h: what a video stream says about itself, read on the processor before a
 * block is given it: H.264 and HEVC parameter sets (the readers are the S9's, hakios.mfc_stream.h), an AV1 sequence
 * header and a VP9 key frame's header. Plain C, bounded, no allocation; run on a computer over streams ffmpeg made and
 * over damaged ones (tools/vcodec-stream-test.sh).
 *
 *   vcodec_probe()       fills struct vcodec_info for one of the four codecs
 *   vcodec_sets()        whether the H.264 or HEVC parameter sets at hand are a whole chain: every picture parameter
 *                        set names a sequence parameter set that is there, and that (HEVC) a video parameter set that
 *                        is. A block's firmware answers a missing link with a bare "header not found"; this says which
 *
 * The stream is the client's and untrusted: every read is bounded, every value checked before arithmetic, and a header
 * that ends early is an error, never a guess. The syntax is the standards': ITU-T H.264 7.3.2, H.265 7.3.2, the AV1
 * Bitstream & Decoding Process Specification 5.5, the VP9 one 6.2. No decoder's code was used.
 */
#ifndef HAKIOS_VCODEC_STREAM_H
#define HAKIOS_VCODEC_STREAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.mfc_stream.h"
#include "hakios.vcodec.h"

/* ---- bits, most significant first, with no bytes to skip (AV1 and VP9 have no emulation prevention) ---- */

struct vcodec_bits {
	const uint8_t *p;
	size_t bits, at;
	bool over;                      /* a read went past the end: every value since is 0 */
};

static inline uint32_t
vcodec_u(struct vcodec_bits *b, uint32_t n)
{
	uint32_t v = 0;

	if (n > 32 || n > b->bits - b->at) {
		b->over = true;
		b->at = b->bits;
		return 0;
	}
	for (; n > 0; n--, b->at++) {
		v = v << 1 | ((b->p[b->at >> 3] >> (7 - (b->at & 7))) & 1);
	}
	return v;
}

/* AV1's uvlc(): only its length matters here */
static inline void
vcodec_skip_uvlc(struct vcodec_bits *b)
{
	uint32_t zeros = 0;

	while (!b->over && vcodec_u(b, 1) == 0) {
		zeros++;
	}
	if (zeros < 32) {
		(void)vcodec_u(b, zeros);
	}
}

/* AV1's leb128(): up to 8 bytes, a value of at most 32 bits. The bytes it took, 0 when it is not one. */
static inline size_t
vcodec_leb128(const uint8_t *p, size_t bytes, uint32_t *out)
{
	uint64_t v = 0;

	for (size_t i = 0; i < 8 && i < bytes; i++) {
		v |= (uint64_t)(p[i] & 0x7f) << (7 * i);
		if (!(p[i] & 0x80)) {
			if (v > 0xffffffffu) {
				return 0;
			}
			*out = (uint32_t)v;
			return i + 1;
		}
	}
	return 0;
}

/* ---- AV1 ---- */

#define VCODEC_AV1_OBU_SEQUENCE 1u
#define VCODEC_AV1_CP_BT709     1u
#define VCODEC_AV1_TC_SRGB      13u
#define VCODEC_AV1_MC_IDENTITY  0u
#define VCODEC_AV1_FRAMES       8u              /* the reference frames a decoder keeps (7.20) */

/*
 * The next OBU of [*at, bytes): its type and payload. False at the end, or when what is there is not an OBU with its
 * size written (the low-overhead format of a file or an "av01" sample has it).
 */
static inline bool
vcodec_av1_obu(const uint8_t *buf, size_t bytes, size_t *at, uint32_t *type, const uint8_t **payload, size_t *payload_bytes)
{
	size_t here = *at, n;
	uint32_t size = 0;
	uint8_t head;

	if (here >= bytes) {
		return false;
	}
	head = buf[here];
	if ((head & 0x80) != 0 || !(head & 0x02)) {
		return false;                   /* the forbidden bit, or no size */
	}
	here += (head & 0x04) ? 2 : 1;          /* with an extension byte */
	if (here >= bytes || (n = vcodec_leb128(buf + here, bytes - here, &size)) == 0 || size > bytes - here - n) {
		return false;
	}
	*type = (head >> 3) & 15;
	*payload = buf + here + n;
	*payload_bytes = size;
	*at = here + n + size;
	return true;
}

/* color_config() (5.5.2) */
static inline void
vcodec_av1_colour(struct vcodec_bits *b, struct vcodec_info *out)
{
	uint32_t high = vcodec_u(b, 1), mono, primaries = 2, transfer = 2, matrix = 2, sub_x = 1, sub_y = 1;

	out->depth = high ? 10 : 8;
	if (out->profile == 2 && high && vcodec_u(b, 1)) {
		out->depth = 12;
	}
	mono = out->profile == 1 ? 0 : vcodec_u(b, 1);
	if (vcodec_u(b, 1)) {
		primaries = vcodec_u(b, 8);
		transfer = vcodec_u(b, 8);
		matrix = vcodec_u(b, 8);
	}
	if (mono) {
		(void)vcodec_u(b, 1);                   /* color_range */
		out->chroma = 0;
		return;
	}
	if (primaries == VCODEC_AV1_CP_BT709 && transfer == VCODEC_AV1_TC_SRGB && matrix == VCODEC_AV1_MC_IDENTITY) {
		sub_x = sub_y = 0;
	} else {
		(void)vcodec_u(b, 1);
		if (out->profile == 1) {
			sub_x = sub_y = 0;
		} else if (out->profile == 2) {
			sub_x = out->depth == 12 ? vcodec_u(b, 1) : 1;
			sub_y = out->depth == 12 && sub_x ? vcodec_u(b, 1) : 0;
		}
		if (sub_x && sub_y) {
			(void)vcodec_u(b, 2);           /* chroma_sample_position */
		}
	}
	(void)vcodec_u(b, 1);                           /* separate_uv_delta_q */
	out->chroma = sub_x && sub_y ? 1 : sub_x ? 2 : 3;
}

/* the operating points of a sequence header that is not the reduced one; the first one's level is the stream's */
static inline void
vcodec_av1_points(struct vcodec_bits *b, struct vcodec_info *out)
{
	uint32_t model = 0, delay_bits = 0, delays, points;

	if (vcodec_u(b, 1)) {                           /* timing_info_present_flag */
		(void)vcodec_u(b, 32);
		(void)vcodec_u(b, 32);
		if (vcodec_u(b, 1)) {
			vcodec_skip_uvlc(b);
		}
		model = vcodec_u(b, 1);
		if (model) {
			delay_bits = vcodec_u(b, 5) + 1;
			(void)vcodec_u(b, 32);
			(void)vcodec_u(b, 10);
		}
	}
	delays = vcodec_u(b, 1);
	points = vcodec_u(b, 5) + 1;
	for (uint32_t i = 0; i < points && !b->over; i++) {
		uint32_t level;

		(void)vcodec_u(b, 12);
		level = vcodec_u(b, 5);
		if (i == 0) {
			out->level = level;
		}
		if (level > 7) {
			(void)vcodec_u(b, 1);           /* seq_tier */
		}
		if (model && vcodec_u(b, 1)) {
			(void)vcodec_u(b, delay_bits);
			(void)vcodec_u(b, delay_bits);
			(void)vcodec_u(b, 1);
		}
		if (delays && vcodec_u(b, 1)) {
			(void)vcodec_u(b, 4);
		}
	}
}

/* the coding tools between the picture's size and its colour (5.5.1): read past, none of them is asked for here */
static inline void
vcodec_av1_tools(struct vcodec_bits *b, bool reduced)
{
	uint32_t order_hint, screen;

	(void)vcodec_u(b, 3);                           /* 128x128 superblocks, filter intra, intra edge filter */
	if (!reduced) {
		(void)vcodec_u(b, 4);                   /* interintra, masked compound, warped motion, dual filter */
		order_hint = vcodec_u(b, 1);
		if (order_hint) {
			(void)vcodec_u(b, 2);           /* jnt_comp, ref_frame_mvs */
		}
		screen = vcodec_u(b, 1) ? 2 : vcodec_u(b, 1);
		if (screen > 0 && !vcodec_u(b, 1)) {
			(void)vcodec_u(b, 1);           /* seq_force_integer_mv */
		}
		if (order_hint) {
			(void)vcodec_u(b, 3);
		}
	}
	(void)vcodec_u(b, 3);                           /* superres, cdef, restoration */
}

/* an AV1 sequence header OBU's payload. 0 or MFC_STREAM_EINVAL. */
static inline int
vcodec_av1_sequence(const uint8_t *payload, size_t bytes, struct vcodec_info *out)
{
	struct vcodec_bits b = { .p = payload, .bits = bytes > 4096 ? 4096 * 8 : bytes * 8 };
	uint32_t w_bits, h_bits;
	bool reduced;

	*out = (struct vcodec_info){ .codec = VCODEC_AV1, .frames = VCODEC_AV1_FRAMES };
	out->profile = vcodec_u(&b, 3);
	(void)vcodec_u(&b, 1);                          /* still_picture */
	reduced = vcodec_u(&b, 1) != 0;
	if (reduced) {
		out->level = vcodec_u(&b, 5);
	} else {
		vcodec_av1_points(&b, out);
	}
	w_bits = vcodec_u(&b, 4) + 1;
	h_bits = vcodec_u(&b, 4) + 1;
	out->width = vcodec_u(&b, w_bits) + 1;
	out->height = vcodec_u(&b, h_bits) + 1;
	if (!reduced && vcodec_u(&b, 1)) {
		(void)vcodec_u(&b, 7);                  /* frame id lengths */
	}
	vcodec_av1_tools(&b, reduced);
	vcodec_av1_colour(&b, out);
	(void)vcodec_u(&b, 1);                          /* film_grain_params_present */
	if (b.over || out->profile > 2) {
		return MFC_STREAM_EINVAL;
	}
	out->shown_width = out->width;
	out->shown_height = out->height;
	return 0;
}

/* ---- VP9 ---- */

#define VCODEC_VP9_RGB          7u
#define VCODEC_VP9_FRAMES       8u

/* a VP9 key frame's uncompressed header (6.2). 0, MFC_STREAM_ENOENT (a frame, not a key frame), MFC_STREAM_EINVAL. */
static inline int
vcodec_vp9_key(const uint8_t *frame, size_t bytes, struct vcodec_info *out)
{
	struct vcodec_bits b = { .p = frame, .bits = bytes > 4096 ? 4096 * 8 : bytes * 8 };
	uint32_t low, sub_x = 1, sub_y = 1;

	*out = (struct vcodec_info){ .codec = VCODEC_VP9, .depth = 8, .frames = VCODEC_VP9_FRAMES };
	if (vcodec_u(&b, 2) != 2) {
		return MFC_STREAM_EINVAL;               /* frame_marker */
	}
	low = vcodec_u(&b, 1);
	out->profile = vcodec_u(&b, 1) << 1 | low;
	if (out->profile == 3 && vcodec_u(&b, 1) != 0) {
		return MFC_STREAM_EINVAL;
	}
	if (vcodec_u(&b, 1) || vcodec_u(&b, 1)) {
		return b.over ? MFC_STREAM_EINVAL : MFC_STREAM_ENOENT;  /* show_existing_frame, or not a key frame */
	}
	(void)vcodec_u(&b, 2);                          /* show_frame, error_resilient_mode */
	if (vcodec_u(&b, 24) != 0x498342) {
		return MFC_STREAM_EINVAL;               /* frame_sync_code */
	}
	if (out->profile >= 2) {
		out->depth = vcodec_u(&b, 1) ? 12 : 10;
	}
	if (vcodec_u(&b, 3) != VCODEC_VP9_RGB) {
		(void)vcodec_u(&b, 1);                  /* color_range */
		if (out->profile & 1) {
			sub_x = vcodec_u(&b, 1);
			sub_y = vcodec_u(&b, 1);
			(void)vcodec_u(&b, 1);
		}
	} else {
		if (!(out->profile & 1)) {
			return MFC_STREAM_EINVAL;       /* RGB is 4:4:4, which profiles 0 and 2 are not */
		}
		sub_x = sub_y = 0;
		(void)vcodec_u(&b, 1);
	}
	out->chroma = sub_x && sub_y ? 1 : sub_x ? 2 : 3;
	out->width = vcodec_u(&b, 16) + 1;
	out->height = vcodec_u(&b, 16) + 1;
	out->shown_width = out->width;
	out->shown_height = out->height;
	if (vcodec_u(&b, 1)) {                          /* render_and_frame_size_different: a hint for the display, no crop */
		(void)vcodec_u(&b, 32);
	}
	return b.over ? MFC_STREAM_EINVAL : 0;
}

/* ---- all four ---- */

/* 0 with *out; MFC_STREAM_ENOENT: no header in these bytes; MFC_STREAM_EINVAL: one that cannot be */
static inline int
vcodec_probe(uint32_t codec, const uint8_t *buf, size_t bytes, struct vcodec_info *out)
{
	struct mfc_stream_info m = { 0 };
	const uint8_t *payload = NULL;
	size_t at = 0, n = 0;
	uint32_t type = 0;
	int e;

	switch (codec) {
	case VCODEC_H264:
	case VCODEC_HEVC:
		e = mfc_stream_probe(codec == VCODEC_H264 ? MFC_STREAM_H264 : MFC_STREAM_HEVC, buf, bytes, &m);
		if (e != 0) {
			return e;
		}
		*out = (struct vcodec_info){ .codec = codec, .profile = m.profile, .level = m.level, .width = m.width, .height = m.height,
			.shown_width = m.shown_width, .shown_height = m.shown_height, .crop_left = m.crop_left, .crop_top = m.crop_top,
			.depth = m.depth_luma > m.depth_chroma ? m.depth_luma : m.depth_chroma, .chroma = m.chroma,
			.interlaced = m.interlaced, .frames = m.dpb };
		return 0;
	case VCODEC_AV1:
		while (vcodec_av1_obu(buf, bytes, &at, &type, &payload, &n)) {
			if (type == VCODEC_AV1_OBU_SEQUENCE) {
				return vcodec_av1_sequence(payload, n, out);
			}
		}
		return MFC_STREAM_ENOENT;
	case VCODEC_VP9:
		return bytes == 0 ? MFC_STREAM_ENOENT : vcodec_vp9_key(buf, bytes, out);
	default:
		return MFC_STREAM_EINVAL;
	}
}

/* ---- the parameter sets as a chain ---- */

struct vcodec_sets {
	uint32_t vps;                   /* HEVC: bit i, the video parameter set i is there (0..15) */
	uint32_t sps;                   /* bit i: the sequence parameter set i (0..31) */
	uint32_t pps_count;
	uint32_t want_vps, want_sps;    /* what the others name */
};

static inline bool
vcodec_h264_set(struct mfc_bits *b, uint32_t type, struct vcodec_sets *s)
{
	uint32_t id;

	if (type == 7) {
		mfc_skip(b, 24);                /* profile, constraints, level */
		id = mfc_ue_most(b, 31);
		s->sps |= b->bad ? 0 : 1u << id;
	} else if (type == 8) {
		(void)mfc_ue_most(b, 255);
		id = mfc_ue_most(b, 31);
		s->want_sps |= b->bad ? 0 : 1u << id;
		s->pps_count++;
	}
	return !b->bad;
}

static inline bool
vcodec_hevc_set(struct mfc_bits *b, uint32_t type, struct vcodec_sets *s)
{
	uint32_t id, layers, profile, level;

	if (type == 32) {
		id = mfc_u(b, 4);
		s->vps |= b->bad ? 0 : 1u << id;
	} else if (type == 33) {
		id = mfc_u(b, 4);
		s->want_vps |= b->bad ? 0 : 1u << id;
		layers = mfc_u(b, 3);
		mfc_skip(b, 1);
		if (layers > 6) {
			return false;
		}
		mfc_hevc_profile_tier_level(b, layers, &profile, &level);
		id = mfc_ue_most(b, 15);
		s->sps |= b->bad ? 0 : 1u << id;
	} else if (type == 34) {
		(void)mfc_ue_most(b, 63);
		id = mfc_ue_most(b, 15);
		s->want_sps |= b->bad ? 0 : 1u << id;
		s->pps_count++;
	}
	return !b->bad;
}

/* NULL when the Annex B bytes hold a whole chain of parameter sets, else what is missing. *out may be NULL. */
static inline const char *
vcodec_sets(uint32_t codec, const uint8_t *annexb, size_t bytes, struct vcodec_sets *out)
{
	struct vcodec_sets s = { 0 };
	const uint8_t *nal;
	size_t at = 0, n, head = codec == VCODEC_HEVC ? 2 : 1;

	if (codec != VCODEC_H264 && codec != VCODEC_HEVC) {
		return "this codec has no parameter sets";
	}
	while (mfc_annexb_next(annexb, bytes, &at, &nal, &n)) {
		struct mfc_bits b;

		if (n <= head) {
			continue;
		}
		mfc_bits_init(&b, nal + head, n - head);
		if (codec == VCODEC_H264 ? !vcodec_h264_set(&b, nal[0] & 31, &s) : !vcodec_hevc_set(&b, (nal[0] >> 1) & 63, &s)) {
			return "a parameter set that cannot be read";
		}
	}
	if (out != NULL) {
		*out = s;
	}
	if (s.sps == 0) {
		return "no sequence parameter set";
	}
	if (s.pps_count == 0) {
		return "no picture parameter set";
	}
	if ((s.want_sps & ~s.sps) != 0) {
		return "a picture parameter set names a sequence parameter set that is not there";
	}
	if ((s.want_vps & ~s.vps) != 0) {
		return "a sequence parameter set names a video parameter set that is not there";
	}
	return NULL;
}

#endif /* HAKIOS_VCODEC_STREAM_H */
