// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/wave6/hakios.wave6_dec.h: one H.264 or HEVC decode session with a Wave6 video codec, behind the
 * interface all of this kernel's codecs share (hakios.vcodec.h; wave6_dec_ops at the end). Plain C over the block's
 * callbacks, run on a computer against a model of the firmware (tools/wave6-dec-test.sh). It has not run on a phone.
 *
 *   open     CREATE: the instance, its work area, the stream buffer
 *   header   INIT_SEQ over the parameter sets; the firmware's reading has to agree with the processor's; then its
 *            reference pictures are laid out and handed over one by one (SET_FB)
 *   frame    the client's frame (DEC_SET_DISP), then the access unit (PICTURE), its interrupt, its result
 *   flush    FLUSH: every frame of the client's is the client's again, the next access unit has to be a sync frame
 *   close    DESTROY
 *
 * The rules past the shared interface's:
 *   - Everything of a session, the client's frames too, is in one 4 GB window of the block's addresses: a register
 *     holds 32 bits and the top 8 are given once for the instance.
 *   - The block's answers are not trusted: a picture decoded into or shown from a frame this session did not give is
 *     the end of it (VCODEC_E_BROKEN), and a count larger than there can be is too.
 *   - An instance is never made a protected one.
 */
#ifndef HAKIOS_WAVE6_DEC_H
#define HAKIOS_WAVE6_DEC_H

#include "hakios.wave6_cmd.h"
#include "hakios.wave6_mem.h"

#define W6_DEC_FRAMES           24u             /* frames of the client's the block may hold: 16 to be shown, and some */
#define W6_DEC_EXTRA            3u              /* frames wanted beyond the stream's reordering */

enum wave6_dec_state { W6D_CLOSED = 0, W6D_OPEN, W6D_RUNNING, W6D_ENDED };

struct wave6_dec_frame {
	uint64_t y;                     /* 0: no frame here */
	uint32_t tag, seq;
	bool decoded, damaged;
};

struct wave6_dec {
	struct wave6_block *block;
	enum wave6_dec_state state;
	uint32_t std, instance, format;
	bool decode_order;
	struct wave6_arena arena;
	uint32_t work, stream, stream_bytes;
	uint32_t width, height, depth;
	struct vcodec_layout layout;
	uint32_t refs_count;
	struct wave6_ref refs[W6_FB_MAX];
	struct wave6_dec_frame frames[W6_DEC_FRAMES];
	uint32_t seq;
	bool tainted;                   /* since an error, until the next sync frame */
	uint32_t n_in, n_out, n_damaged, n_errors;
};

static inline int
wave6_dec_alive(const struct wave6_dec *d, enum wave6_dec_state want)
{
	if (d->block->state == W6_DEAD) {
		return VCODEC_E_DEAD;
	}
	return d->state == want ? VCODEC_OK : VCODEC_E_STATE;
}

static inline int
wave6_dec_open(void *self, const struct vcodec_dec_config *c)
{
	struct wave6_dec *d = self;
	struct wave6_block *b = d->block;
	uint64_t work, stream;
	int e;

	if ((e = wave6_dec_alive(d, W6D_CLOSED)) != VCODEC_OK) {
		return e;
	}
	if (c->codec != VCODEC_H264 && c->codec != VCODEC_HEVC) {
		return VCODEC_E_NOTSUP;
	}
	*d = (struct wave6_dec){ .block = b, .std = c->codec == VCODEC_H264 ? W6_STD_H264_DEC : W6_STD_HEVC_DEC, .format = c->format,
		.decode_order = c->decode_order };
	if (c->format >= VCODEC_FORMATS || !wave6_has(b, d->std, c->format == VCODEC_P010)) {
		return VCODEC_E_NOTSUP;
	}
	if (c->stream_bytes < W6_STREAM_MIN || !wave6_arena_open(&d->arena, c->base, c->bytes) || !wave6_same_window(&d->arena, b->temp_at,
	    b->chip->temp)) {
		return VCODEC_E_ARG;
	}
	work = wave6_arena_take(&d->arena, b->chip->work_dec);
	stream = wave6_arena_take(&d->arena, c->stream_bytes);
	if (work == 0 || stream == 0) {
		return VCODEC_E_NOMEM;
	}
	d->work = (uint32_t)work;
	d->stream = (uint32_t)stream;
	d->stream_bytes = c->stream_bytes;
	wave6_wr(b, W6_CREATE_WORK, d->work);
	wave6_wr(b, W6_CREATE_WORK_BYTES, b->chip->work_dec);
	wave6_wr(b, W6_CREATE_STREAM, d->stream);
	wave6_wr(b, W6_CREATE_STREAM_BYTES, d->stream_bytes);
	wave6_wr(b, W6_CREATE_STREAM_PARAM, W6_STREAM_LITTLE);
	wave6_wr(b, W6_CREATE_ADDR_EXT, (uint32_t)(d->arena.base >> 32));
	wave6_wr(b, W6_CREATE_DISPLAY_MODE, d->decode_order ? 1 : 0);
	wave6_wr(b, W6_CREATE_CORES, W6_CORES_ONE);
	wave6_wr(b, W6_CREATE_PRIORITY, 0);
	wave6_wr(b, W6_CREATE_TEMP, (uint32_t)b->temp_at);
	wave6_wr(b, W6_CREATE_TEMP_BYTES, b->chip->temp);
	if ((e = wave6_send(b, d->std, 0, W6_CMD_CREATE)) != VCODEC_OK) {
		return e;
	}
	d->instance = wave6_rd(b, W6_RET_INSTANCE_ID);
	if (d->instance >= b->chip->instances) {
		b->state = W6_DEAD;             /* nobody can close it by a number it cannot have */
		return VCODEC_E_DEAD;
	}
	d->state = W6D_OPEN;
	return VCODEC_OK;
}

static inline uint32_t
wave6_dec_stream(void *self, uint64_t *at)
{
	const struct wave6_dec *d = self;

	*at = (d->arena.base & ~0xffffffffull) | d->stream;
	return d->stream_bytes > W6_STREAM_PAD ? d->stream_bytes - W6_STREAM_PAD : 0;
}

/* where the stream is for the next command: from the start of its buffer, whole access units only */
static inline void
wave6_dec_give(const struct wave6_dec *d, uint32_t bytes, uint32_t option)
{
	wave6_wr(d->block, W6_DEC_READ, d->stream);
	wave6_wr(d->block, W6_DEC_WRITE, d->stream + bytes);
	wave6_wr(d->block, W6_DEC_STREAM_OPTION, option);
}

/* one of the block's own pictures handed over */
static inline int
wave6_dec_register(struct wave6_dec *d, uint32_t i)
{
	const struct wave6_ref *r = &d->refs[i];
	struct wave6_block *b = d->block;

	wave6_wr(b, W6_FB_SIZE, d->width << 16 | d->height);
	wave6_wr(b, W6_FB_INFO, 1u << 25 | d->depth << 21 | d->depth << 17);
	wave6_wr(b, W6_FB_DEFAULT_CDF, 0);
	wave6_wr(b, W6_FB_SEGMENT_MAP, 0);
	wave6_wr(b, W6_FB_MOTION_AHEAD, 0);
	wave6_wr(b, W6_OPTION, W6_FB_OPTION_ONLY | (i == 0 ? W6_FB_OPTION_FIRST : 0));
	wave6_wr(b, W6_FB_NUM, i << 24 | i << 16 | i << 5 | i);
	wave6_wr(b, W6_FB_LUMA, r->luma);
	wave6_wr(b, W6_FB_CHROMA, r->chroma);
	wave6_wr(b, W6_FB_CR, W6_FB_CR_NONE);
	wave6_wr(b, W6_FB_LUMA_TABLE, r->luma_table);
	wave6_wr(b, W6_FB_CHROMA_TABLE, r->chroma_table);
	wave6_wr(b, W6_FB_CR_TABLE, r->chroma_half);
	wave6_wr(b, W6_FB_MOTION, r->motion);
	return wave6_send(b, d->std, d->instance, W6_CMD_SET_FB);
}

/* the firmware's reading of the header into *need, checked against itself, the block's table and the processor's reading */
static inline int
wave6_dec_judge(struct wave6_dec *d, const struct vcodec_info *probe, struct vcodec_need *need)
{
	const struct wave6_block *b = d->block;
	uint32_t size = wave6_rd(b, W6_RD_SIZE), samples = wave6_rd(b, W6_RD_SAMPLES);
	uint32_t v = wave6_rd(b, W6_RD_CROP_V), h = wave6_rd(b, W6_RD_CROP_H);
	uint32_t motion = wave6_rd(b, W6_RD_MOTION_COUNT), reorder = wave6_rd(b, W6_RD_REORDER);
	uint32_t luma = samples & 15, chroma = (samples >> 4) & 15, idc = (samples >> 8) & 15;

	d->width = size >> 16;
	d->height = size & 0xffff;
	d->depth = luma > chroma ? luma : chroma;
	d->refs_count = wave6_rd(b, W6_RD_FBC_COUNT);
	if (motion > d->refs_count) {
		d->refs_count = motion;
	}
	if (vcodec_cap_find(b->chip->caps, d->std == W6_STD_H264_DEC ? VCODEC_H264 : VCODEC_HEVC, false, d->format, d->width, d->height,
	    NULL) == NULL || idc != 1 || d->depth != (d->format == VCODEC_P010 ? 10u : 8u)) {
		return VCODEC_E_NOTSUP;
	}
	if ((h >> 16) + (h & 0xffff) >= d->width || (v >> 16) + (v & 0xffff) >= d->height || d->refs_count == 0 ||
	    d->refs_count > W6_FB_MAX || reorder > 16) {
		return VCODEC_E_STREAM;
	}
	need->width = d->width;
	need->height = d->height;
	need->crop_x = h >> 16;
	need->crop_y = v >> 16;
	need->crop_w = d->width - (h >> 16) - (h & 0xffff);
	need->crop_h = d->height - (v >> 16) - (v & 0xffff);
	need->frames = reorder + W6_DEC_EXTRA;
	if (probe != NULL && (need->crop_w != probe->shown_width || need->crop_h != probe->shown_height ||
	    need->crop_x != probe->crop_left || need->crop_y != probe->crop_top)) {
		wave6_say(b, "the firmware and the parameter-set reader disagree on the picture: not taken");
		return VCODEC_E_STREAM;
	}
	return VCODEC_OK;
}

static inline int
wave6_dec_header(void *self, uint32_t bytes, const struct vcodec_info *probe, struct vcodec_need *need)
{
	struct wave6_dec *d = self;
	struct wave6_block *b = d->block;
	struct wave6_ref_bytes sizes;
	uint64_t at;
	int e;

	if ((e = wave6_dec_alive(d, W6D_OPEN)) != VCODEC_OK) {
		return e;
	}
	if (bytes == 0) {
		return VCODEC_E_ARG;
	}
	if (bytes > wave6_dec_stream(d, &at)) {
		return VCODEC_E_TOOBIG;
	}
	wave6_dec_give(d, bytes, W6_STREAM_PICTURE_END);
	wave6_wr(b, W6_OPTION, 1);
	if ((e = wave6_send(b, d->std, d->instance, W6_CMD_INIT_SEQ)) != VCODEC_OK ||
	    (e = wave6_wait(b, W6_INT_INIT_SEQ, d->instance)) != VCODEC_OK ||
	    (e = wave6_query(b, d->std, d->instance, W6_QUERY_RESULT)) != VCODEC_OK) {
		return e;
	}
	if (wave6_rd(b, W6_RD_SUCCESS) != 1) {
		b->why = wave6_rd(b, W6_RD_ERROR);
		return VCODEC_E_STREAM;
	}
	if ((e = wave6_dec_judge(d, probe, need)) != VCODEC_OK) {
		return e;
	}
	if (!vcodec_layout_of(d->format, d->width, d->height, W6_STRIDE_ALIGN, W6_ROW_ALIGN, &d->layout)) {
		return VCODEC_E_NOTSUP;
	}
	need->stride = d->layout.stride;
	need->rows = d->layout.rows;
	need->y_bytes = d->layout.y_bytes;
	need->uv_bytes = d->layout.uv_bytes;
	sizes = wave6_ref_size(d->std, d->width, d->height, d->depth);
	if (!wave6_refs_take(&d->arena, &sizes, d->refs_count, d->refs)) {
		return VCODEC_E_NOMEM;
	}
	for (uint32_t i = 0; i < d->refs_count; i++) {
		if ((e = wave6_dec_register(d, i)) != VCODEC_OK) {
			d->state = W6D_ENDED;   /* some of its pictures and not others: nothing to go on from */
			return e;
		}
	}
	d->state = W6D_RUNNING;
	d->tainted = true;                      /* nothing is known until a sync frame */
	return VCODEC_OK;
}

/* the slot of the frame whose luma plane is at the register's 32 bits, or -1 */
static inline int
wave6_dec_slot(const struct wave6_dec *d, uint32_t y)
{
	for (uint32_t i = 0; i < W6_DEC_FRAMES; i++) {
		if (d->frames[i].y != 0 && (uint32_t)d->frames[i].y == y) {
			return (int)i;
		}
	}
	return -1;
}

static inline bool
wave6_dec_holds(void *self, uint64_t y)
{
	const struct wave6_dec *d = self;
	int i = wave6_dec_slot(d, (uint32_t)y);

	return i >= 0 && d->frames[i].y == y;
}

/* a frame of the client's handed over for a finished picture */
static inline int
wave6_dec_lend(struct wave6_dec *d, uint64_t y, uint64_t uv)
{
	struct wave6_block *b = d->block;
	uint32_t slot = 0;
	int e;

	if (((y | uv) & (W6_STRIDE_ALIGN - 1)) != 0 || !wave6_same_window(&d->arena, y, d->layout.y_bytes) ||
	    !wave6_same_window(&d->arena, uv, d->layout.uv_bytes) || (y < uv + d->layout.uv_bytes && uv < y + d->layout.y_bytes) ||
	    (y < d->arena.end && y + d->layout.y_bytes > d->arena.base) || (uv < d->arena.end && uv + d->layout.uv_bytes > d->arena.base)) {
		return VCODEC_E_ARG;
	}
	if (wave6_dec_holds(d, y)) {
		return VCODEC_E_BUSY;
	}
	while (slot < W6_DEC_FRAMES && d->frames[slot].y != 0) {
		slot++;
	}
	if (slot == W6_DEC_FRAMES) {
		return VCODEC_E_FULL;
	}
	wave6_wr(b, W6_DISP_FORMAT, W6_DISP_TWO_PLANES | (d->format == VCODEC_P010 ? W6_DISP_16BIT : 0) | d->layout.stride);
	wave6_wr(b, W6_DISP_SIZE, d->width << 16 | d->height);
	wave6_wr(b, W6_DISP_INFO, d->depth << 22 | d->depth << 18 | 1u << 16);
	wave6_wr(b, W6_OPTION, 0);
	wave6_wr(b, W6_DISP_Y, (uint32_t)y);
	wave6_wr(b, W6_DISP_CB, (uint32_t)uv);
	wave6_wr(b, W6_DISP_CR, 0);
	wave6_wr(b, W6_DISP_PVRIC, 0);
	if ((e = wave6_send(b, d->std, d->instance, W6_CMD_DEC_SET_DISP)) != VCODEC_OK) {
		return e;
	}
	d->frames[slot] = (struct wave6_dec_frame){ .y = y };
	return VCODEC_OK;
}

/* the result of one PICTURE, read out of the registers and into *out and the frames' table */
static inline int
wave6_dec_result(struct wave6_dec *d, uint32_t tag, uint32_t flags, struct vcodec_shown *out)
{
	struct wave6_block *b = d->block;
	uint32_t note = wave6_rd(b, W6_RD_NOTE), damage = wave6_rd(b, W6_RD_DAMAGE), released = wave6_rd(b, W6_RD_RELEASED);
	bool good = wave6_rd(b, W6_RD_SUCCESS) == 1;
	int i;

	if (note & W6_NOTE_CHANGED) {
		d->state = W6D_ENDED;
		return VCODEC_E_RESIZED;
	}
	if (!good) {
		b->why = wave6_rd(b, W6_RD_ERROR);
	}
	if (!(flags & VCODEC_LAST)) {
		if (!good || damage >> 16 != 0 || (note & W6_NOTE_NO_FRAME)) {
			d->tainted = true;
			d->n_errors++;
		} else if (flags & VCODEC_SYNC) {
			d->tainted = false;
		}
	}
	if (wave6_rd(b, W6_RD_DECODED) != 0) {
		i = wave6_dec_slot(d, wave6_rd(b, W6_RD_DECODED_AT));
		if (i < 0) {
			d->state = W6D_ENDED;
			return VCODEC_E_BROKEN;
		}
		d->frames[i].decoded = true;
		d->frames[i].damaged = d->tainted;
		d->frames[i].tag = tag;
		d->frames[i].seq = d->seq;
	}
	if (wave6_rd(b, W6_RD_SHOWN) != 0) {
		i = wave6_dec_slot(d, wave6_rd(b, W6_RD_SHOWN_AT));
		if (i < 0 || !d->frames[i].decoded) {
			d->state = W6D_ENDED;
			return VCODEC_E_BROKEN;
		}
		out->shown = true;
		out->damaged = d->frames[i].damaged;
		out->y = d->frames[i].y;
		out->tag = d->frames[i].tag;
		d->frames[i].y = 0;             /* no reference of the block's: the client's again */
		d->n_out++;
		d->n_damaged += out->damaged;
	}
	if (released > W6_FB_MAX) {
		d->state = W6D_ENDED;
		return VCODEC_E_BROKEN;
	}
	for (uint32_t n = 0; n < released; n++) {
		i = wave6_dec_slot(d, wave6_rd(b, W6_RD_RELEASED_AT + 4 * n));
		if (i >= 0) {
			d->frames[i].y = 0;     /* let go of without having been shown */
		}
	}
	if (wave6_rd(b, W6_RD_END) != 0) {
		out->finished = true;
		d->state = W6D_ENDED;
	}
	return good ? VCODEC_OK : VCODEC_E_STREAM;
}

static inline int
wave6_dec_frame(void *self, uint32_t bytes, uint32_t tag, uint32_t flags, uint64_t y, uint64_t uv, struct vcodec_shown *out)
{
	struct wave6_dec *d = self;
	struct wave6_block *b = d->block;
	bool last = (flags & VCODEC_LAST) != 0;
	uint64_t at;
	int e;

	*out = (struct vcodec_shown){ 0 };
	if ((e = wave6_dec_alive(d, W6D_RUNNING)) != VCODEC_OK) {
		return e;
	}
	if (last != (bytes == 0)) {
		return VCODEC_E_ARG;
	}
	if (bytes > wave6_dec_stream(d, &at)) {
		d->tainted = true;
		d->n_errors++;
		return VCODEC_E_TOOBIG;
	}
	if (!last) {
		if ((e = wave6_dec_lend(d, y, uv)) != VCODEC_OK) {
			if (e == VCODEC_E_STREAM) {
				d->tainted = true;      /* refused for a reason of the block's: this access unit is lost */
				d->n_errors++;
			}
			return e;
		}
		out->taken = true;
		d->seq++;
		d->n_in++;
	}
	wave6_dec_give(d, bytes, last ? W6_STREAM_LAST : W6_STREAM_PICTURE_END);
	wave6_wr(b, W6_OPTION, 0);
	wave6_wr(b, W6_DEC_SRAM, W6_DEC_SRAM_BOTH);
	wave6_wr(b, W6_DEC_WATCH, d->std == W6_STD_HEVC_DEC ? W6_WATCH_HEVC : W6_WATCH_H264);
	wave6_wr(b, W6_DEC_USER_DATA, 0);
	wave6_wr(b, W6_DEC_LAYERS, W6_DEC_LAYERS_ALL);
	wave6_wr(b, W6_DEC_STAMP, tag);
	e = wave6_send(b, d->std, d->instance, W6_CMD_PICTURE);
	if (e == VCODEC_OK) {
		if ((e = wave6_wait(b, W6_INT_PICTURE, d->instance)) == VCODEC_OK) {
			e = wave6_query(b, d->std, d->instance, W6_QUERY_RESULT);
		}
	}
	if (e != VCODEC_OK) {
		d->tainted = true;
		d->n_errors++;
	} else {
		e = wave6_dec_result(d, tag, flags, out);
	}
	/* a picture that came out at once is not held any more; nor is a frame let go of */
	out->taken = out->taken && wave6_dec_holds(d, y);
	return e;
}

static inline int
wave6_dec_flush(void *self)
{
	struct wave6_dec *d = self;
	int e;

	if ((e = wave6_dec_alive(d, W6D_RUNNING)) != VCODEC_OK) {
		return e;
	}
	e = wave6_send(d->block, d->std, d->instance, W6_CMD_FLUSH);
	if (e == VCODEC_OK) {
		e = wave6_query(d->block, d->std, d->instance, W6_QUERY_FLUSHED);
	}
	if (e != VCODEC_OK) {
		d->state = W6D_ENDED;           /* which frames it kept is not known */
		return e == VCODEC_E_STREAM ? VCODEC_E_BROKEN : e;
	}
	for (uint32_t i = 0; i < W6_DEC_FRAMES; i++) {
		d->frames[i] = (struct wave6_dec_frame){ 0 };
	}
	d->tainted = true;
	return VCODEC_OK;
}

static inline int
wave6_dec_close(void *self)
{
	struct wave6_dec *d = self;
	int e;

	if (d->block->state == W6_DEAD) {
		return VCODEC_E_DEAD;
	}
	if (d->state == W6D_CLOSED) {
		return VCODEC_OK;
	}
	if ((e = wave6_destroy(d->block, d->std, d->instance)) != VCODEC_OK) {
		if (e == VCODEC_E_BROKEN) {
			d->block->state = W6_DEAD;      /* it keeps the instance, and may write to its frames */
			e = VCODEC_E_DEAD;
		}
		return e;
	}
	*d = (struct wave6_dec){ .block = d->block };
	return VCODEC_OK;
}

static inline bool
wave6_dec_dead(void *self)
{
	const struct wave6_dec *d = self;

	return d->block->state == W6_DEAD;
}

static const struct vcodec_dec_ops wave6_dec_ops = {
	wave6_dec_open, wave6_dec_stream, wave6_dec_header, wave6_dec_frame, wave6_dec_holds, wave6_dec_flush, wave6_dec_close, wave6_dec_dead,
};

#endif /* HAKIOS_WAVE6_DEC_H */
