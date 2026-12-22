// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/wave6/hakios.wave6_enc.h: one H.264 or HEVC encode session with a Wave6 video codec, behind the
 * interface all of this kernel's codecs share (hakios.vcodec.h; wave6_enc_ops at the end). Plain C over the block's
 * callbacks, run on a computer against a model of the firmware (tools/wave6-enc-test.sh). It has not run on a phone.
 *
 *   open      CREATE, every parameter at once (ENC_SET_PARAM), what the firmware wants for them, its reference
 *             pictures laid out and handed over (SET_FB)
 *   frame     one source picture in, its stream out (PICTURE, its interrupt, its result)
 *   set_rate  another bit rate from the next picture on (ENC_SET_PARAM again, that one parameter named)
 *   close     DESTROY
 *
 * What the encoder is set to: a sync frame and then P pictures that each lean on the one before, so nothing is held
 * back and nothing comes out of order; one slice; headers with every sync frame (a stream may be joined at any); 8-bit
 * H.264 as High, 10-bit as High 10, HEVC as Main and Main 10. Rate control is the firmware's: constant or variable bit
 * rate with a decoder's buffer, or a fixed quantiser.
 *
 * The coded size is a multiple of 8 (HEVC) or 16 (H.264) and the stream's crop brings it back to the size asked for;
 * the client pads its pictures to need->rows, because the block reads that far.
 */
#ifndef HAKIOS_WAVE6_ENC_H
#define HAKIOS_WAVE6_ENC_H

#include "hakios.wave6_cmd.h"
#include "hakios.wave6_mem.h"

#define W6_ENC_GOP_MAX          2047u
#define W6_ENC_GOP_SINGLE       9u              /* the pattern: each picture leans on the one before */
#define W6_ENC_SOURCES          8u              /* tags kept while the block has the pictures */

enum wave6_enc_state { W6E_CLOSED = 0, W6E_RUNNING, W6E_DRAINING, W6E_ENDED };

struct wave6_enc {
	struct wave6_block *block;
	enum wave6_enc_state state;
	uint32_t std, instance;
	struct vcodec_enc_config config;
	struct wave6_arena arena;
	uint32_t work, stream, table;
	uint32_t width, height;         /* what the block is given: multiples of 8 */
	uint32_t refs_count;
	struct wave6_ref refs[W6_FB_MAX];
	uint32_t seq;
	uint32_t tag[W6_ENC_SOURCES];
	uint32_t n_in, n_out, n_dropped;
	uint64_t n_bytes;
};

/* ---- the parameters' registers, from the configuration alone ---- */

static inline uint32_t
wave6_enc_sps(const struct vcodec_enc_config *c)
{
	uint32_t depth = c->format == VCODEC_P010 ? 10 : 8, v;

	v = depth << 14 | (c->level == 0 ? 1u << 28 : 0);
	if (c->codec == VCODEC_H264) {
		return v | c->level << 3 | (depth == 10 ? 5u : 4u);     /* High 10, High */
	}
	/* strong intra smoothing, transform skip, SAO, temporal motion prediction */
	return v | 1u << 27 | 1u << 25 | 1u << 24 | 1u << 23 | (c->level * 3) << 3 | (depth == 10 ? 2u : 1u);
}

static inline uint32_t
wave6_enc_pps(const struct vcodec_enc_config *c)
{
	uint32_t v = 1u << 2;           /* the deblocking filter on, and across slices */

	return c->codec == VCODEC_H264 ? v | 1u << 30 | 1u << 29 : v;   /* CABAC, the 8x8 transform */
}

static inline uint32_t
wave6_enc_qp(const struct vcodec_enc_config *c)
{
	uint32_t mid = (c->min_qp + c->max_qp) / 2;

	return c->rate == VCODEC_RATE_QP ? c->qp : mid;
}

static inline uint32_t
wave6_enc_intra(const struct vcodec_enc_config *c)
{
	if (c->codec == VCODEC_H264) {
		return 1u << 28 | c->gop << 17 | wave6_enc_qp(c);
	}
	return c->gop << 16 | 1u << 9 | wave6_enc_qp(c) << 3 | 2u;      /* 2: a sync frame is an IDR picture */
}

static inline uint32_t
wave6_enc_rate(const struct vcodec_enc_config *c)
{
	uint32_t v = 8u << 20 | 0x3fu << 14 | 3u << 7;  /* the start: a half-full buffer, a quantiser of its choice; 3 a step */

	if (c->rate == VCODEC_RATE_QP) {
		return v;
	}
	return v | (c->rate == VCODEC_RATE_CBR ? 64u << 24 | 1u << 13 : 16u << 24) | 1u << 1 | 1u;
}

static inline uint32_t
wave6_enc_colour(const struct vcodec_enc_config *c)
{
	bool said = c->primaries != 2 || c->transfer != 2 || c->matrix != 2;

	return (uint32_t)c->full_range << 25 | (uint32_t)c->matrix << 17 | (uint32_t)c->transfer << 9 | (uint32_t)c->primaries << 1 | said;
}

/* the side the stream codes: what the crop brings back from */
static inline uint32_t
wave6_enc_coded(const struct vcodec_enc_config *c, uint32_t side)
{
	return (uint32_t)wave6_up(side, c->codec == VCODEC_H264 ? 16 : 8);
}

static inline void
wave6_enc_params(const struct wave6_enc *e)
{
	const struct vcodec_enc_config *c = &e->config;
	const struct wave6_block *b = e->block;
	uint64_t bits = (uint64_t)c->stream_bytes * 8;
	uint32_t most = bits > 1500000000u ? 1500000000u : (uint32_t)bits;
	static const uint16_t unused[] = {
		W6_EP_MAP_ENDIAN, W6_EP_SLICE, W6_EP_REFRESH, W6_EP_HVS, W6_EP_TURN, W6_EP_TICK, W6_EP_TIME_SCALE, W6_EP_BACKGROUND,
		W6_EP_VUI, W6_EP_HRD, W6_EP_QUANT1, W6_EP_QUANT2, W6_EP_CUSTOM_GOP, W6_EP_TILE,
	};

	for (size_t i = 0; i < sizeof(unused) / sizeof(unused[0]); i++) {
		wave6_wr(b, unused[i], 0);
	}
	wave6_wr(b, W6_OPTION, W6_EP_OPTION_ALL);
	wave6_wr(b, W6_EP_ENABLE, 0);
	wave6_wr(b, W6_EP_SIZE, e->height << 16 | e->width);
	wave6_wr(b, W6_EP_SPS, wave6_enc_sps(c));
	wave6_wr(b, W6_EP_PPS, wave6_enc_pps(c));
	wave6_wr(b, W6_EP_GOP, 1u << 16 | W6_ENC_GOP_SINGLE);
	wave6_wr(b, W6_EP_INTRA, wave6_enc_intra(c));
	wave6_wr(b, W6_EP_CROP_V, (wave6_enc_coded(c, c->height) - c->height) << 16);
	wave6_wr(b, W6_EP_CROP_H, (wave6_enc_coded(c, c->width) - c->width) << 16);
	wave6_wr(b, W6_EP_RDO, 1u << 21 | 1u << 3);
	wave6_wr(b, W6_EP_INTRA_QP, c->max_qp << 6 | c->min_qp);
	wave6_wr(b, W6_EP_INTER_QP, c->max_qp << 18 | c->min_qp << 12 | c->max_qp << 6 | c->min_qp);
	wave6_wr(b, W6_EP_FRAME_RATE, c->frame_rate);
	wave6_wr(b, W6_EP_BIT_RATE, c->rate == VCODEC_RATE_QP ? 0 : c->bitrate);
	wave6_wr(b, W6_EP_MAX_BIT_RATE, c->rate == VCODEC_RATE_QP ? 0 : c->max_bitrate);
	wave6_wr(b, W6_EP_RATE, wave6_enc_rate(c));
	wave6_wr(b, W6_EP_BUFFER_MS, c->rate == VCODEC_RATE_QP ? 1000 : c->buffer_ms);
	wave6_wr(b, W6_EP_TICKS_PER_PICTURE, c->codec == VCODEC_HEVC ? 100 : 0);
	wave6_wr(b, W6_EP_MAX_INTRA_BITS, most);
	wave6_wr(b, W6_EP_MAX_INTER_BITS, most);
	wave6_wr(b, W6_EP_NON_VCL, 1u << 1);    /* the colour is said in the stream */
	wave6_wr(b, W6_EP_ROUNDING, 85u << 13 | 171u << 2);
	wave6_wr(b, W6_EP_COLOUR, wave6_enc_colour(c));
}

/* a command that ends with an interrupt and a result: ENC_SET_PARAM and PICTURE */
static inline int
wave6_enc_run(struct wave6_enc *e, uint32_t cmd, uint32_t reason)
{
	struct wave6_block *b = e->block;
	int err;

	if ((err = wave6_send(b, e->std, e->instance, cmd)) != VCODEC_OK || (err = wave6_wait(b, reason, e->instance)) != VCODEC_OK ||
	    (err = wave6_query(b, e->std, e->instance, W6_QUERY_RESULT)) != VCODEC_OK) {
		return err;
	}
	if (wave6_rd(b, W6_RE_SUCCESS) != 1) {
		b->why = wave6_rd(b, W6_RE_ERROR);
		return VCODEC_E_STREAM;
	}
	return VCODEC_OK;
}

static inline int
wave6_enc_create(struct wave6_enc *e)
{
	struct wave6_block *b = e->block;
	int err;

	wave6_wr(b, W6_CREATE_WORK, e->work);
	wave6_wr(b, W6_CREATE_WORK_BYTES, b->chip->work_enc);
	wave6_wr(b, W6_CREATE_STREAM, e->stream);
	wave6_wr(b, W6_CREATE_STREAM_BYTES, e->config.stream_bytes);
	wave6_wr(b, W6_CREATE_STREAM_PARAM, W6_STREAM_LITTLE);
	wave6_wr(b, W6_CREATE_SOURCE_OPTION, 0);
	wave6_wr(b, W6_CREATE_ADDR_EXT, (uint32_t)(e->arena.base >> 32));
	wave6_wr(b, W6_CREATE_CORES, W6_CORES_ONE);
	wave6_wr(b, W6_CREATE_PRIORITY, 0);
	wave6_wr(b, W6_CREATE_TEMP, (uint32_t)b->temp_at);
	wave6_wr(b, W6_CREATE_TEMP_BYTES, b->chip->temp);
	wave6_wr(b, W6_CREATE_AR_TABLE, e->table);
	if ((err = wave6_send(b, e->std, 0, W6_CMD_CREATE)) != VCODEC_OK) {
		return err;
	}
	e->instance = wave6_rd(b, W6_RET_INSTANCE_ID);
	if (e->instance >= b->chip->instances) {
		b->state = W6_DEAD;
		return VCODEC_E_DEAD;
	}
	e->state = W6E_ENDED;                   /* open, and good for a close alone until it is all set up */
	return VCODEC_OK;
}

/* the reference pictures, all in one SET_FB */
static inline int
wave6_enc_register(struct wave6_enc *e, uint32_t motion)
{
	const struct wave6_block *b = e->block;

	wave6_wr(b, W6_OPTION, W6_FB_OPTION_ONLY | W6_FB_OPTION_FIRST);
	wave6_wr(b, W6_FB_INFO, 0);
	wave6_wr(b, W6_FB_SIZE, wave6_enc_coded(&e->config, e->width) << 16 | wave6_enc_coded(&e->config, e->height));
	wave6_wr(b, W6_FB_NUM, (e->refs_count - 1) << 16 | (motion - 1));
	wave6_wr(b, W6_FB_STRIDE, wave6_enc_luma_stride(e->width) << 16 | wave6_enc_chroma_stride(e->width));
	wave6_wr(b, W6_FB_DEFAULT_CDF, 0);
	for (uint32_t i = 0; i < e->refs_count; i++) {
		const struct wave6_ref *r = &e->refs[i];

		wave6_wr(b, W6_FB_LUMA + i * W6_FB_STEP, r->luma);
		wave6_wr(b, W6_FB_CHROMA + i * W6_FB_STEP, r->chroma);
		wave6_wr(b, W6_FB_CR + i * W6_FB_CR_STEP, W6_FB_CR_NONE);
		wave6_wr(b, W6_FB_LUMA_TABLE + i * W6_FB_STEP, r->luma_table);
		wave6_wr(b, W6_FB_CHROMA_TABLE + i * W6_FB_STEP, r->chroma_table);
		wave6_wr(b, W6_FB_CR_TABLE + i * W6_FB_CR_STEP, r->chroma_half);
		wave6_wr(b, W6_FB_MOTION + i * W6_FB_STEP, r->motion);
		wave6_wr(b, W6_FB_SMALL + i * W6_FB_STEP, r->small);
	}
	return wave6_send(e->block, e->std, e->instance, W6_CMD_SET_FB);
}

static inline int
wave6_enc_open(void *self, const struct vcodec_enc_config *c, struct vcodec_enc_need *need)
{
	struct wave6_enc *e = self;
	struct wave6_block *b = e->block;
	struct wave6_ref_bytes sizes;
	uint32_t depth = c->format == VCODEC_P010 ? 10 : 8, motion, sources;
	uint64_t work, stream, table;
	const char *wrong;
	int err;

	if (b->state == W6_DEAD) {
		return VCODEC_E_DEAD;
	}
	if (e->state != W6E_CLOSED) {
		return VCODEC_E_STATE;
	}
	if ((wrong = vcodec_enc_config_wrong(b->chip->caps, c)) != NULL || c->gop > W6_ENC_GOP_MAX) {
		wave6_say(b, wrong != NULL ? wrong : "more pictures between sync frames than the block counts");
		return VCODEC_E_ARG;
	}
	*e = (struct wave6_enc){ .block = b, .config = *c, .std = c->codec == VCODEC_H264 ? W6_STD_H264_ENC : W6_STD_HEVC_ENC,
		.width = (uint32_t)wave6_up(c->width, 8), .height = (uint32_t)wave6_up(c->height, 8) };
	if (!wave6_has(b, e->std, depth == 10)) {
		return VCODEC_E_NOTSUP;
	}
	if (c->stream_bytes < W6_STREAM_MIN || !wave6_arena_open(&e->arena, c->base, c->bytes) || !wave6_same_window(&e->arena, b->temp_at,
	    b->chip->temp)) {
		return VCODEC_E_ARG;
	}
	work = wave6_arena_take(&e->arena, b->chip->work_enc);
	stream = wave6_arena_take(&e->arena, c->stream_bytes);
	table = wave6_arena_take(&e->arena, W6_AR_BYTES);
	if (work == 0 || stream == 0 || table == 0) {
		return VCODEC_E_NOMEM;
	}
	e->work = (uint32_t)work;
	e->stream = (uint32_t)stream;
	e->table = (uint32_t)table;
	if ((err = wave6_enc_create(e)) != VCODEC_OK) {
		return err;
	}
	wave6_enc_params(e);
	if ((err = wave6_enc_run(e, W6_CMD_ENC_SET_PARAM, W6_INT_ENC_SET_PARAM)) != VCODEC_OK) {
		return err;
	}
	e->refs_count = wave6_rd(b, W6_RE_FBC_COUNT);
	motion = wave6_rd(b, W6_RE_MOTION_COUNT);
	sources = wave6_rd(b, W6_RE_SOURCES);
	if (e->refs_count > W6_FB_MAX || motion == 0 || motion > e->refs_count || sources > W6_ENC_SOURCES) {
		return VCODEC_E_BROKEN;         /* numbers no encoder of this kind has */
	}
	sizes = wave6_ref_size(e->std, e->width, e->height, depth);
	if (!wave6_refs_take(&e->arena, &sizes, e->refs_count, e->refs)) {
		return VCODEC_E_NOMEM;
	}
	if ((err = wave6_enc_register(e, motion)) != VCODEC_OK) {
		return err;
	}
	need->stride_align = W6_STRIDE_ALIGN;
	need->rows = e->height;
	need->sources = sources == 0 ? 1 : sources;
	e->state = W6E_RUNNING;
	return VCODEC_OK;
}

/* whether the block may be pointed at this source: aligned, long enough rows, in the session's window, not in its memory */
static inline bool
wave6_enc_source_fits(const struct wave6_enc *e, const struct vcodec_source *s)
{
	uint64_t least = (uint64_t)e->width * (e->config.format == VCODEC_P010 ? 2 : 1);
	uint64_t y_bytes = (uint64_t)s->stride * e->height, uv_bytes = y_bytes / 2;

	return s->stride >= least && s->stride <= 0xffffu && ((s->stride | s->y | s->uv) & (W6_STRIDE_ALIGN - 1)) == 0 &&
	    wave6_same_window(&e->arena, s->y, y_bytes) && wave6_same_window(&e->arena, s->uv, uv_bytes) &&
	    (s->y >= e->arena.end || s->y + y_bytes <= e->arena.base) && (s->uv >= e->arena.end || s->uv + uv_bytes <= e->arena.base);
}

static inline void
wave6_enc_source(const struct wave6_enc *e, const struct vcodec_source *s)
{
	const struct wave6_block *b = e->block;

	wave6_wr(b, W6_EN_SOURCE_INDEX, s != NULL ? e->seq % W6_ENC_SOURCES : W6_EN_NO_SOURCE);
	wave6_wr(b, W6_EN_SOURCE_Y, s != NULL ? (uint32_t)s->y : 0);
	wave6_wr(b, W6_EN_SOURCE_U, s != NULL ? (uint32_t)s->uv : 0);
	wave6_wr(b, W6_EN_SOURCE_V, 0);
	wave6_wr(b, W6_EN_SOURCE_STRIDE, s != NULL ? s->stride << 16 | s->stride : 0);
	wave6_wr(b, W6_EN_SOURCE_FORMAT, W6_EN_SOURCE_420 | (e->config.format == VCODEC_P010 ? W6_EN_SOURCE_10BIT : 0));
	wave6_wr(b, W6_EN_SOURCE_BUS, 0);
	wave6_wr(b, W6_EN_CODE, W6_EN_CODE_PICTURE | (s == NULL ? 1u << 10 : 0));
	wave6_wr(b, W6_EN_PICTURE, (e->config.codec == VCODEC_HEVC ? W6_EN_INTRA_ALL : 0) | (s != NULL && s->sync ? W6_EN_FORCE_SYNC : 0));
	wave6_wr(b, W6_EN_STAMP, s != NULL ? s->tag : 0);
}

/* the result: what came out, checked against the stream buffer and the sources that went in */
static inline int
wave6_enc_result(struct wave6_enc *e, struct vcodec_coded *out)
{
	const struct wave6_block *b = e->block;
	uint32_t index = wave6_rd(b, W6_RE_INDEX), at = wave6_rd(b, W6_RE_READ), bytes = wave6_rd(b, W6_RE_BYTES);
	uint32_t source = wave6_rd(b, W6_RE_SOURCE);

	if (index == W6_RE_INDEX_END) {
		out->finished = true;
		e->state = W6E_ENDED;
		return VCODEC_OK;
	}
	if (index == W6_RE_INDEX_DELAY) {
		return VCODEC_OK;               /* taken, nothing out yet */
	}
	if (index >= e->refs_count || source >= W6_ENC_SOURCES) {
		e->state = W6E_ENDED;
		return VCODEC_E_BROKEN;
	}
	out->tag = e->tag[source];
	if (wave6_rd(b, W6_RE_SKIPPED) != 0) {
		out->dropped = true;
		e->n_dropped++;
		return VCODEC_OK;
	}
	/* (a stream before its buffer wraps round to one far past it) */
	if (bytes == 0 || at - e->stream > e->config.stream_bytes || bytes > e->config.stream_bytes - (at - e->stream)) {
		e->state = W6E_ENDED;
		return VCODEC_E_BROKEN;
	}
	out->bytes = bytes;
	out->at = (e->arena.base & ~0xffffffffull) | at;
	out->sync = (wave6_rd(b, W6_RE_TYPE) & 0xffff) == W6_TYPE_IDR;
	out->qp = wave6_rd(b, W6_RE_QP);
	e->n_out++;
	e->n_bytes += bytes;
	return VCODEC_OK;
}

static inline int
wave6_enc_frame(void *self, const struct vcodec_source *s, struct vcodec_coded *out)
{
	struct wave6_enc *e = self;
	struct wave6_block *b = e->block;
	int err;

	*out = (struct vcodec_coded){ 0 };
	if (b->state == W6_DEAD) {
		return VCODEC_E_DEAD;
	}
	if (e->state != W6E_RUNNING && !(e->state == W6E_DRAINING && s == NULL)) {
		return VCODEC_E_STATE;
	}
	if (s != NULL && !wave6_enc_source_fits(e, s)) {
		return VCODEC_E_ARG;
	}
	wave6_wr(b, W6_OPTION, 0);
	wave6_wr(b, W6_EN_STREAM, e->stream);
	wave6_wr(b, W6_EN_STREAM_BYTES, e->config.stream_bytes);
	wave6_wr(b, W6_EN_STREAM_OPTION, W6_EN_STREAM_LINES);
	wave6_wr(b, W6_EN_SRAM, W6_EN_SRAM_BOTH);
	wave6_wr(b, W6_EN_REPORT, 0);
	wave6_wr(b, W6_EN_MOTION0, 0);
	wave6_wr(b, W6_EN_MOTION1, 0);
	wave6_wr(b, W6_EN_MAP, 0);
	wave6_wr(b, W6_EN_MAP_AT, 0);
	wave6_wr(b, W6_EN_LONG_TERM, 0);
	for (uint32_t i = 0; i < 4; i++) {
		wave6_wr(b, W6_EN_SEI0 + 4 * i, 0);
	}
	wave6_enc_source(e, s);
	if (s != NULL) {
		e->tag[e->seq % W6_ENC_SOURCES] = s->tag;
		e->seq++;
		e->n_in++;
	} else {
		e->state = W6E_DRAINING;
	}
	if ((err = wave6_enc_run(e, W6_CMD_PICTURE, W6_INT_PICTURE)) != VCODEC_OK) {
		return err;
	}
	return wave6_enc_result(e, out);
}

static inline int
wave6_enc_set_rate(void *self, uint32_t bitrate)
{
	struct wave6_enc *e = self;
	struct wave6_block *b = e->block;
	struct vcodec_enc_config next = e->config;
	int err;

	if (b->state == W6_DEAD) {
		return VCODEC_E_DEAD;
	}
	if (e->state != W6E_RUNNING) {
		return VCODEC_E_STATE;
	}
	next.bitrate = bitrate;
	if (next.rate == VCODEC_RATE_QP || vcodec_enc_config_wrong(b->chip->caps, &next) != NULL) {
		return VCODEC_E_ARG;
	}
	wave6_wr(b, W6_OPTION, W6_EP_OPTION_CHANGE);
	wave6_wr(b, W6_EP_ENABLE, W6_EP_CHANGE_BIT_RATE);
	wave6_wr(b, W6_EP_BIT_RATE, bitrate);
	if ((err = wave6_enc_run(e, W6_CMD_ENC_SET_PARAM, W6_INT_ENC_SET_PARAM)) == VCODEC_OK) {
		e->config = next;
	}
	return err;
}

static inline int
wave6_enc_close(void *self)
{
	struct wave6_enc *e = self;
	int err;

	if (e->block->state == W6_DEAD) {
		return VCODEC_E_DEAD;
	}
	if (e->state == W6E_CLOSED) {
		return VCODEC_OK;
	}
	if ((err = wave6_destroy(e->block, e->std, e->instance)) != VCODEC_OK) {
		if (err == VCODEC_E_BROKEN) {
			e->block->state = W6_DEAD;
			err = VCODEC_E_DEAD;
		}
		return err;
	}
	*e = (struct wave6_enc){ .block = e->block };
	return VCODEC_OK;
}

static inline bool
wave6_enc_dead(void *self)
{
	const struct wave6_enc *e = self;

	return e->block->state == W6_DEAD;
}

static const struct vcodec_enc_ops wave6_enc_ops = {
	wave6_enc_open, wave6_enc_frame, wave6_enc_set_rate, wave6_enc_close, wave6_enc_dead,
};

#endif /* HAKIOS_WAVE6_ENC_H */
