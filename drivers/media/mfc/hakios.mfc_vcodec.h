// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/mfc/hakios.mfc_vcodec.h: the Exynos 9810's MFC behind the interface all of this kernel's video codecs
 * share (drivers/media/codec/hakios.vcodec.h). It adds no register and no rule of its own: every call is one or two of
 * hakios.mfc_session.h's, whose errors and results are put in the shared words. Plain C, run against the same model of
 * the firmware as the session itself (tools/mfc-vcodec-test.sh).
 *
 * The S9's driver that runs on phones today (the iOS 27 fork's bsd/dev/starlte_mfc.c) still calls the session directly;
 * it changes over when the device node it serves is the shared one, on a phone, not here.
 *
 * What this block is to a client: H.264 and HEVC decode, 8 bits, 4:2:0, up to 4096 a side. No flush (its firmware ends
 * an instance that is drained, and a session that drops its references has not been tried on a phone): a client closes
 * and opens. No encoder: the block has one, no driver here speaks to it.
 */
#ifndef HAKIOS_MFC_VCODEC_H
#define HAKIOS_MFC_VCODEC_H

#include "hakios.mfc_session.h"
#include "hakios.vcodec.h"

/* the smallest side is one macroblock */
static const struct vcodec_cap mfc_vcodec_rows[] = {
	{ VCODEC_H264, false, 1u << VCODEC_NV12, 16, 16, MFC_STREAM_MAX_SIDE, MFC_STREAM_MAX_SIDE },
	{ VCODEC_HEVC, false, 1u << VCODEC_NV12, 16, 16, MFC_STREAM_MAX_SIDE, MFC_STREAM_MAX_SIDE },
};
static const struct vcodec_caps mfc_vcodec_caps = { "Exynos MFC v10", mfc_vcodec_rows, sizeof(mfc_vcodec_rows) / sizeof(mfc_vcodec_rows[0]) };

struct mfc_vcodec {
	struct mfc_io io;
	struct mfc_session s;
};

/* the session's errno in the shared words; EIO is a dead block or a session past use, which the session itself knows */
static inline int
mfc_vcodec_err(const struct mfc_session *s, int e)
{
	switch (e) {
	case 0:         return VCODEC_OK;
	case EINVAL:    return VCODEC_E_ARG;
	case ENXIO:     return VCODEC_E_STATE;
	case ENOMEM:    return VCODEC_E_NOMEM;
	case EFBIG:     return VCODEC_E_TOOBIG;
	case EBUSY:     return s->state == MFC_S_RUNNING ? VCODEC_E_BUSY : VCODEC_E_STATE;
	case ENOSPC:    return VCODEC_E_FULL;
	case EBADMSG:   return VCODEC_E_STREAM;
	case ESTALE:    return VCODEC_E_RESIZED;
	default:        return mfc_session_dead(s) ? VCODEC_E_DEAD : VCODEC_E_BROKEN;
	}
}

static inline int
mfc_vcodec_open(void *self, const struct vcodec_dec_config *c)
{
	struct mfc_vcodec *v = self;
	int e;

	if (c->codec != VCODEC_H264 && c->codec != VCODEC_HEVC) {
		return VCODEC_E_NOTSUP;
	}
	if (c->format != VCODEC_NV12) {
		return VCODEC_E_NOTSUP;
	}
	if (v->s.state != MFC_S_CLOSED && !mfc_session_dead(&v->s)) {
		return VCODEC_E_STATE;
	}
	e = mfc_session_open(&v->s, &v->io, c->codec == VCODEC_H264 ? MFC_STREAM_H264 : MFC_STREAM_HEVC, c->base, c->bytes, c->stream_bytes);
	if (e == 0 && c->decode_order) {
		e = mfc_session_decode_order(&v->s);
	}
	return mfc_vcodec_err(&v->s, e);
}

static inline uint32_t
mfc_vcodec_stream(void *self, uint64_t *at)
{
	const struct mfc_vcodec *v = self;

	*at = v->s.cpb_at;
	return mfc_session_stream_room(&v->s);
}

static inline int
mfc_vcodec_header(void *self, uint32_t bytes, const struct vcodec_info *probe, struct vcodec_need *need)
{
	struct mfc_vcodec *v = self;
	struct mfc_stream_info m = { 0 };
	int e;

	if (probe != NULL) {
		if (probe->depth != 8 || probe->chroma != 1) {
			return VCODEC_E_NOTSUP;
		}
		m = (struct mfc_stream_info){ .codec = v->s.codec, .width = probe->width, .height = probe->height,
			.shown_width = probe->shown_width, .shown_height = probe->shown_height, .crop_left = probe->crop_left,
			.crop_top = probe->crop_top, .depth_luma = 8, .depth_chroma = 8, .chroma = 1, .dpb = probe->frames };
	}
	e = mfc_session_header(&v->s, &v->io, bytes, probe != NULL ? &m : NULL);
	if (e == 0) {
		e = mfc_session_buffers(&v->s, &v->io);
	}
	if (e == 0) {
		*need = (struct vcodec_need){ .width = v->s.width, .height = v->s.height, .crop_x = v->s.crop_x, .crop_y = v->s.crop_y,
			.crop_w = v->s.crop_w, .crop_h = v->s.crop_h, .stride = v->s.stride, .rows = v->s.rows, .y_bytes = v->s.plane0,
			.uv_bytes = v->s.plane1, .frames = v->s.slots };
	}
	return mfc_vcodec_err(&v->s, e);
}

static inline int
mfc_vcodec_frame(void *self, uint32_t bytes, uint32_t tag, uint32_t flags, uint64_t y, uint64_t uv, struct vcodec_shown *out)
{
	struct mfc_vcodec *v = self;
	struct mfc_frame_result r;
	int e;

	*out = (struct vcodec_shown){ 0 };
	if (y > 0xffffffffu || uv > 0xffffffffu) {
		return VCODEC_E_ARG;            /* the block's addresses are 32 bits wide */
	}
	e = mfc_session_frame(&v->s, &v->io, bytes, tag, ((flags & VCODEC_SYNC) ? MFC_FRAME_SYNC : 0) |
	    ((flags & VCODEC_LAST) ? MFC_FRAME_LAST : 0), (uint32_t)y, (uint32_t)uv, &r);
	out->taken = r.slot >= 0;
	out->finished = r.finished;
	out->shown = r.shown;
	out->damaged = r.shown_damaged;
	out->y = r.shown_slot >= 0 ? v->s.slot_y[r.shown_slot] : 0;
	out->tag = r.shown_tag;
	return mfc_vcodec_err(&v->s, e);
}

static inline bool
mfc_vcodec_holds(void *self, uint64_t y)
{
	const struct mfc_vcodec *v = self;
	uint32_t held = v->s.used | v->s.pending;

	for (uint32_t i = 0; i < v->s.slots; i++) {
		if ((held & (1u << i)) && v->s.slot_y[i] == y) {
			return true;
		}
	}
	return false;
}

static inline int
mfc_vcodec_flush(void *self)
{
	(void)self;
	return VCODEC_E_NOTSUP;
}

static inline int
mfc_vcodec_close(void *self)
{
	struct mfc_vcodec *v = self;

	return mfc_vcodec_err(&v->s, mfc_session_close(&v->s, &v->io));
}

static inline bool
mfc_vcodec_dead(void *self)
{
	const struct mfc_vcodec *v = self;

	return mfc_session_dead(&v->s);
}

static const struct vcodec_dec_ops mfc_vcodec_ops = {
	mfc_vcodec_open, mfc_vcodec_stream, mfc_vcodec_header, mfc_vcodec_frame, mfc_vcodec_holds, mfc_vcodec_flush, mfc_vcodec_close, mfc_vcodec_dead,
};

#endif /* HAKIOS_MFC_VCODEC_H */
