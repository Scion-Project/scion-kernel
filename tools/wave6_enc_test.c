// SPDX-License-Identifier: MIT-0
/*
 * tools/wave6_enc_test.c: drivers/media/wave6/hakios.wave6_enc.h against the model firmware (tools/wave6/model.h says
 * what the model is), as a client of hakios.vcodec.h uses it: only through wave6_enc_ops.
 */
#include "model.h"

static struct wave6_block b;
static struct wave6_enc e;
static struct vcodec_enc_need need;
static struct vcodec_coded out;
static const struct vcodec_enc_ops *ops = &wave6_enc_ops;

static struct vcodec_enc_config
config(uint32_t codec, uint32_t format)
{
	return (struct vcodec_enc_config){ .codec = codec, .format = format, .base = SESSION_BASE, .bytes = SESSION_BYTES,
		.stream_bytes = 1u << 20, .width = 644, .height = 362, .frame_rate = 30, .rate = VCODEC_RATE_CBR, .bitrate = 2000000,
		.max_bitrate = 3000000, .buffer_ms = 1500, .qp = 30, .min_qp = 10, .max_qp = 42, .gop = 60, .level = 41,
		.primaries = 9, .transfer = 16, .matrix = 9, .full_range = true };
}

static void
fresh(const char *name)
{
	current = name;
	model_reset();
	memset(&b, 0, sizeof(b));
	memset(&e, 0, sizeof(e));
	e.block = &b;
	CHECK(wave6_init(&b, &io, &chip, TEMP_BASE) == VCODEC_OK);
}

static int
begin(const char *name, struct vcodec_enc_config c)
{
	fresh(name);
	return ops->open(&e, &c, &need);
}

static void
end(void)
{
	CHECK(ops->close(&e) == VCODEC_OK && !M.open && e.state == W6E_CLOSED && e.block == &b);
	CHECK(M.violations == 0);
	if (M.violations != 0) {
		printf("  the model [%s]: %s\n", current, M.why);
	}
}

static uint32_t
param(uint32_t reg)
{
	return M.e_param[(reg - 0x300) / 4];
}

static struct vcodec_source
source(int f, uint32_t tag, bool sync)
{
	uint32_t stride = e.config.format == VCODEC_P010 ? 1312 : 672;
	struct vcodec_source s = { .y = frame_y(f), .uv = frame_y(f) + (uint64_t)stride * need.rows, .stride = stride, .tag = tag, .sync = sync };

	memcpy(mem_at(s.uv, 4), &tag, 4);
	return s;
}

static int
picture(int f, uint32_t tag, bool sync)
{
	struct vcodec_source s = source(f, tag, sync);

	return ops->frame(&e, &s, &out);
}

/* the stream that came out is the one of the source with this tag */
static bool
coded(uint32_t tag, bool sync)
{
	struct coded c;

	if (out.bytes != sizeof(c) || out.tag != tag || out.sync != sync || out.qp != 27 || out.dropped || out.finished) {
		return false;
	}
	memcpy(&c, mem_at(out.at, sizeof(c)), sizeof(c));
	return c.magic == CODED_MAGIC && c.tag == tag;
}

static void
plays(uint32_t codec, uint32_t format)
{
	CHECK(begin("a stream", config(codec, format)) == VCODEC_OK);
	CHECK(need.stride_align == 32 && need.rows == 368 && need.sources == 1 && M.e_fb_set);
	for (uint32_t i = 0; i < 20; i++) {
		CHECK(picture((int)(i % 3), 500 + i, i == 7) == VCODEC_OK && coded(500 + i, i == 0 || i == 7));
	}
	CHECK(ops->frame(&e, NULL, &out) == VCODEC_OK && out.finished && out.bytes == 0);
	CHECK(ops->frame(&e, NULL, &out) == VCODEC_E_STATE && picture(0, 1, false) == VCODEC_E_STATE);
	CHECK(e.n_in == 20 && e.n_out == 20 && e.n_dropped == 0 && e.n_bytes == 20 * sizeof(struct coded));
	end();
	CHECK(ops->close(&e) == VCODEC_OK);
}

/* the parameters' registers, against values put together by hand from the fields' places */
static void
parameters(void)
{
	struct vcodec_enc_config c = config(VCODEC_HEVC, VCODEC_NV12);

	CHECK(begin("HEVC's parameters", c) == VCODEC_OK);
	CHECK(param(W6_EP_SIZE) == (368u << 16 | 648));
	CHECK(param(W6_EP_SPS) == (0x0b800000u | 8u << 14 | 123u << 3 | 1));
	CHECK(param(W6_EP_PPS) == 4 && param(W6_EP_GOP) == 0x10009);
	CHECK(param(W6_EP_INTRA) == (60u << 16 | 1u << 9 | 26u << 3 | 2));
	CHECK(param(W6_EP_CROP_V) == 6u << 16 && param(W6_EP_CROP_H) == 4u << 16);
	CHECK(param(W6_EP_INTRA_QP) == (42u << 6 | 10) && param(W6_EP_INTER_QP) == (42u << 18 | 10u << 12 | 42u << 6 | 10));
	CHECK(param(W6_EP_FRAME_RATE) == 30 && param(W6_EP_BIT_RATE) == 2000000 && param(W6_EP_MAX_BIT_RATE) == 3000000);
	CHECK(param(W6_EP_RATE) == (64u << 24 | 8u << 20 | 0x3fu << 14 | 1u << 13 | 3u << 7 | 3) && param(W6_EP_BUFFER_MS) == 1500);
	CHECK(param(W6_EP_TICKS_PER_PICTURE) == 100 && param(W6_EP_MAX_INTRA_BITS) == 8u << 20 && param(W6_EP_MAX_INTER_BITS) == 8u << 20);
	CHECK(param(W6_EP_COLOUR) == (1u << 25 | 9u << 17 | 16u << 9 | 9u << 1 | 1) && param(W6_EP_NON_VCL) == 2);
	CHECK(param(W6_EP_ENABLE) == 0 && param(W6_EP_SLICE) == 0 && param(W6_EP_TILE) == 0 && param(W6_EP_VUI) == 0);
	end();

	c = config(VCODEC_H264, VCODEC_NV12);
	c.rate = VCODEC_RATE_VBR;
	c.level = 0;
	c.primaries = c.transfer = c.matrix = 2;
	c.full_range = false;
	CHECK(begin("H.264's parameters", c) == VCODEC_OK);
	CHECK(param(W6_EP_SPS) == (1u << 28 | 8u << 14 | 4) && param(W6_EP_PPS) == 0x60000004u);
	CHECK(param(W6_EP_INTRA) == (1u << 28 | 60u << 17 | 26));
	CHECK(param(W6_EP_CROP_V) == 6u << 16 && param(W6_EP_CROP_H) == 12u << 16);
	CHECK(param(W6_EP_RATE) == (16u << 24 | 8u << 20 | 0x3fu << 14 | 3u << 7 | 3) && param(W6_EP_TICKS_PER_PICTURE) == 0);
	CHECK(param(W6_EP_COLOUR) == (2u << 17 | 2u << 9 | 2u << 1));
	end();

	c = config(VCODEC_HEVC, VCODEC_P010);
	c.rate = VCODEC_RATE_QP;
	c.matrix = c.primaries = 2;
	CHECK(begin("a fixed quantiser, ten bits", c) == VCODEC_OK);
	CHECK(param(W6_EP_SPS) == (0x0b800000u | 10u << 14 | 123u << 3 | 2) && ((param(W6_EP_INTRA) >> 3) & 63) == 30);
	CHECK(param(W6_EP_RATE) == (8u << 20 | 0x3fu << 14 | 3u << 7) && param(W6_EP_BIT_RATE) == 0 && param(W6_EP_MAX_BIT_RATE) == 0);
	CHECK(param(W6_EP_BUFFER_MS) == 1000 && (param(W6_EP_COLOUR) & 1) == 1);
	CHECK(ops->set_rate(&e, 1000000) == VCODEC_E_ARG);
	end();

	c = config(VCODEC_H264, VCODEC_P010);
	CHECK(wave6_enc_sps(&c) == (10u << 14 | 41u << 3 | 5));
	c.stream_bytes = 0x10000000;            /* bits past what the register holds */
	fresh("a huge stream buffer");
	e.config = c;
	wave6_enc_params(&e);
	CHECK(M.reg[W6_EP_MAX_INTRA_BITS / 4] == 1500000000u);
}

static void
rate(void)
{
	CHECK(begin("another bit rate", config(VCODEC_HEVC, VCODEC_NV12)) == VCODEC_OK);
	CHECK(ops->set_rate(&e, 1234567) == VCODEC_OK && param(W6_EP_BIT_RATE) == 1234567 && e.config.bitrate == 1234567);
	CHECK(picture(0, 1, false) == VCODEC_OK && coded(1, true));
	CHECK(ops->set_rate(&e, 3000001) == VCODEC_E_ARG && ops->set_rate(&e, 30) == VCODEC_E_ARG && e.config.bitrate == 1234567);
	M.refuse_cmd = W6_CMD_ENC_SET_PARAM;
	M.refuse_why = W6_WHY_COMMAND;
	M.refuse_times = 1;
	CHECK(ops->set_rate(&e, 2000000) == VCODEC_E_STREAM && e.config.bitrate == 1234567);
	CHECK(ops->frame(&e, NULL, &out) == VCODEC_OK && out.finished && ops->set_rate(&e, 2000000) == VCODEC_E_STATE);
	end();
}

static void
refusals(void)
{
	struct vcodec_enc_config c;

	c = config(VCODEC_AV1, VCODEC_NV12);
	CHECK(begin("AV1", c) == VCODEC_E_ARG && said[0] != 0 && !M.open);
	c = config(VCODEC_HEVC, VCODEC_NV12);
	c.gop = 2048;
	CHECK(begin("a long pattern", c) == VCODEC_E_ARG && said[0] != 0);
	c.gop = 2047;
	CHECK(begin("the longest pattern", c) == VCODEC_OK);
	end();
	c = config(VCODEC_H264, VCODEC_P010);
	CHECK(begin("ten-bit H.264 from a core without", c) == VCODEC_E_NOTSUP);
	c = config(VCODEC_HEVC, VCODEC_NV12);
	c.stream_bytes = W6_STREAM_MIN - 4096;
	CHECK(begin("a small stream buffer", c) == VCODEC_E_ARG);
	c = config(VCODEC_HEVC, VCODEC_NV12);
	c.base += 64;
	CHECK(begin("memory off a page", c) == VCODEC_E_ARG);
	c = config(VCODEC_HEVC, VCODEC_NV12);
	c.base -= 0x100000000ull;
	CHECK(begin("memory in another window", c) == VCODEC_E_ARG && !M.open);
	c = config(VCODEC_HEVC, VCODEC_NV12);
	c.bytes = 0x80000 + (1u << 20);
	CHECK(begin("no room for the table", c) == VCODEC_E_NOMEM && !M.open);
	c.bytes += 0x10000;
	CHECK(begin("no room for the pictures", c) == VCODEC_E_NOMEM && M.open && !M.e_fb_set);
	CHECK(picture(0, 1, false) == VCODEC_E_STATE);
	end();

	c = config(VCODEC_HEVC, VCODEC_NV12);
	CHECK(begin("opened twice", c) == VCODEC_OK && ops->open(&e, &c, &need) == VCODEC_E_STATE);
	end();

	fresh("an instance refused");
	M.refuse_cmd = W6_CMD_CREATE;
	M.refuse_why = W6_WHY_MEMORY;
	M.refuse_times = 1;
	CHECK(ops->open(&e, &c, &need) == VCODEC_E_STREAM && b.why == W6_WHY_MEMORY && e.state == W6E_CLOSED);
	end();
	fresh("an instance past the last");
	M.id_next = 32;
	CHECK(ops->open(&e, &c, &need) == VCODEC_E_DEAD && ops->dead(&e) && ops->close(&e) == VCODEC_E_DEAD);

#define SAID(what, field, value) \
	fresh(what); M.field = (value); CHECK(ops->open(&e, &c, &need) == VCODEC_E_BROKEN && !M.e_fb_set); end()
	SAID("no pictures", e_refs, 0);
	SAID("too many pictures", e_refs, 32);
	SAID("no motion vectors", e_motion, 0);
	SAID("more motion vectors than pictures", e_motion, 3);
	SAID("more sources than numbers", e_sources, 9);
#undef SAID
	fresh("sources it does not say");
	M.e_sources = 0;
	CHECK(ops->open(&e, &c, &need) == VCODEC_OK && need.sources == 1);
	end();
	fresh("its pictures refused");
	M.refuse_cmd = W6_CMD_SET_FB;
	M.refuse_why = W6_WHY_MEMORY;
	M.refuse_times = 1;
	CHECK(ops->open(&e, &c, &need) == VCODEC_E_STREAM && picture(0, 1, false) == VCODEC_E_STATE);
	end();
}

static void
sources(void)
{
	struct vcodec_source s;

	CHECK(begin("sources that cannot be", config(VCODEC_HEVC, VCODEC_NV12)) == VCODEC_OK);
#define SOURCE(change) s = source(0, 1, false); change; CHECK(ops->frame(&e, &s, &out) == VCODEC_E_ARG && e.n_in == 0)
	SOURCE(s.y += 16);
	SOURCE(s.uv += 16);
	SOURCE(s.stride += 16);
	SOURCE(s.stride = 640);                         /* the block reads 648 */
	SOURCE(s.stride = 0x10000);
	SOURCE(s.y = 0);
	SOURCE(s.y -= 0x100000000ull);
	SOURCE(s.uv += 0x100000000ull);
	SOURCE(s.y = SESSION_BASE);
	SOURCE(s.y = SESSION_BASE + SESSION_BYTES - 4096);
	SOURCE(s.uv = SESSION_BASE + 0x2000);
#undef SOURCE
	s = source(0, 1, false);
	CHECK(ops->frame(&e, &s, &out) == VCODEC_OK && coded(1, true));
	end();
	CHECK(begin("ten-bit rows", config(VCODEC_HEVC, VCODEC_P010)) == VCODEC_OK);
	s = source(0, 1, false);
	s.stride = 1280;                                /* two bytes a sample: 1296 */
	CHECK(ops->frame(&e, &s, &out) == VCODEC_E_ARG);
	end();
}

static void
answers(void)
{
	struct vcodec_enc_config c = config(VCODEC_HEVC, VCODEC_NV12);

	fresh("held back");
	M.e_delay = 2;
	M.e_sources = 3;
	CHECK(ops->open(&e, &c, &need) == VCODEC_OK && need.sources == 3);
	CHECK(picture(0, 10, false) == VCODEC_OK && out.bytes == 0 && !out.finished && picture(1, 11, false) == VCODEC_OK && out.bytes == 0);
	for (uint32_t i = 2; i < 12; i++) {
		CHECK(picture((int)(i % 3), 10 + i, false) == VCODEC_OK && coded(8 + i, i == 2));
	}
	CHECK(ops->frame(&e, NULL, &out) == VCODEC_OK && coded(20, false) && picture(0, 1, false) == VCODEC_E_STATE);
	CHECK(ops->frame(&e, NULL, &out) == VCODEC_OK && coded(21, false));
	CHECK(ops->frame(&e, NULL, &out) == VCODEC_OK && out.finished);
	end();

	CHECK(begin("left out", c) == VCODEC_OK);
	M.e_skipped = 1;
	CHECK(picture(0, 5, false) == VCODEC_OK && out.dropped && out.tag == 5 && out.bytes == 0 && e.n_dropped == 1 && e.n_out == 0);
	M.e_skipped = 0;
	CHECK(picture(0, 6, false) == VCODEC_OK && coded(6, false));
	end();

	CHECK(begin("failed", c) == VCODEC_OK);
	M.e_success = 0;
	CHECK(picture(0, 5, false) == VCODEC_E_STREAM && b.why == 0x4001 && out.bytes == 0);
	M.e_success = 1;
	CHECK(picture(0, 6, false) == VCODEC_OK && coded(6, false));
	end();

#define ANSWER(what, field, value) \
	CHECK(begin(what, c) == VCODEC_OK); M.field = (value); CHECK(picture(0, 5, false) == VCODEC_E_BROKEN && out.bytes == 0); \
	CHECK(picture(0, 6, false) == VCODEC_E_STATE); end()
	ANSWER("a picture past the last", e_force_index, 2);
	ANSWER("a source past the last", e_force_source, 8);
	ANSWER("more stream than its buffer", e_force_bytes, (1u << 20) + 1);
	ANSWER("a stream before its buffer", e_force_at, (uint32_t)SESSION_BASE + 16);
	ANSWER("a stream past its buffer", e_force_at, (uint32_t)SESSION_BASE + 0x80000 + (1u << 20) + 16);
#undef ANSWER
	CHECK(begin("a stream over its buffer's end", c) == VCODEC_OK);
	M.e_force_at = (uint32_t)SESSION_BASE + 0x80000 + (1u << 20) - 4;
	CHECK(picture(0, 5, false) == VCODEC_E_BROKEN);
	end();

	CHECK(begin("no interrupt", c) == VCODEC_OK && !ops->dead(&e));
	M.no_interrupt = true;
	CHECK(picture(0, 5, false) == VCODEC_E_DEAD && ops->dead(&e));
	CHECK(picture(0, 5, false) == VCODEC_E_DEAD && ops->set_rate(&e, 1000000) == VCODEC_E_DEAD && ops->close(&e) == VCODEC_E_DEAD);
	CHECK(ops->open(&e, &c, &need) == VCODEC_E_DEAD);

	CHECK(begin("an instance it keeps", c) == VCODEC_OK);
	M.refuse_cmd = W6_CMD_DESTROY;
	M.refuse_why = W6_WHY_COMMAND;
	M.refuse_times = 1;
	CHECK(ops->close(&e) == VCODEC_E_DEAD && ops->dead(&e));
}

int
main(void)
{
	plays(VCODEC_H264, VCODEC_NV12);
	plays(VCODEC_HEVC, VCODEC_NV12);
	plays(VCODEC_HEVC, VCODEC_P010);
	parameters();
	rate();
	refusals();
	sources();
	answers();
	return finish("wave6-enc");
}
