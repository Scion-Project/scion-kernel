// SPDX-License-Identifier: MIT-0
/*
 * tools/wave6_dec_test.c: drivers/media/wave6/hakios.wave6_dec.h against the model firmware (tools/wave6/model.h says
 * what the model is), as a client of hakios.vcodec.h uses it: only through wave6_dec_ops.
 */
#include "model.h"

static struct wave6_block b;
static struct wave6_dec d;
static struct vcodec_need need;
static struct vcodec_info probe;
static struct vcodec_shown out;
static const struct vcodec_dec_ops *ops = &wave6_dec_ops;

static struct vcodec_dec_config
config(uint32_t codec, uint32_t format)
{
	return (struct vcodec_dec_config){ .codec = codec, .format = format, .base = SESSION_BASE, .bytes = SESSION_BYTES,
		.stream_bytes = W6_STREAM_MIN };
}

static struct hdr
header(uint32_t depth)
{
	return (struct hdr){ .magic = HDR_MAGIC, .width = 640, .height = 368, .crop_l = 2, .crop_r = 4, .crop_t = 6, .crop_b = 2,
		.refs = 5, .reorder = 2, .motion = 1, .depth = depth, .chroma = 1 };
}

static uint32_t
put(const void *what, uint32_t bytes)
{
	uint64_t at = 0;
	uint32_t room = ops->stream(&d, &at);

	CHECK(room == W6_STREAM_MIN - 1024 && at >= SESSION_BASE && at < SESSION_BASE + SESSION_BYTES);
	memcpy(mem_at(at, bytes), what, bytes);
	return bytes;
}

static void
fresh(const char *name)
{
	current = name;
	model_reset();
	memset(&b, 0, sizeof(b));
	memset(&d, 0, sizeof(d));
	d.block = &b;
	CHECK(wave6_init(&b, &io, &chip, TEMP_BASE) == VCODEC_OK);
}

/* open, and the header h read: what header() answered */
static int
begin(const char *name, struct vcodec_dec_config c, struct hdr h)
{
	int e;

	fresh(name);
	if ((e = ops->open(&d, &c)) != VCODEC_OK) {
		return e;
	}
	probe = (struct vcodec_info){ .codec = c.codec, .shown_width = h.width - h.crop_l - h.crop_r, .crop_left = h.crop_l,
		.shown_height = h.height - h.crop_t - h.crop_b, .crop_top = h.crop_t };
	return ops->header(&d, put(&h, sizeof(h)), &probe, &need);
}

static void
end(void)
{
	CHECK(ops->close(&d) == VCODEC_OK && !M.open && d.state == W6D_CLOSED && d.block == &b);
	CHECK(M.violations == 0);
	if (M.violations != 0) {
		printf("  the model [%s]: %s\n", current, M.why);
	}
}

/* one access unit into frame f */
static int
unit(uint32_t poc, uint32_t tag, uint32_t flags, int f)
{
	struct au au = { AU_MAGIC, poc, flags & VCODEC_SYNC, 0 };

	return ops->frame(&d, put(&au, sizeof(au)), tag, flags, frame_y(f), frame_y(f) + need.y_bytes, &out);
}

static int
bad_unit(uint32_t poc, uint32_t tag, uint32_t flags, int f, uint32_t what)
{
	struct au au = { AU_MAGIC, poc, flags & VCODEC_SYNC, what };

	return ops->frame(&d, put(&au, sizeof(au)), tag, flags, frame_y(f), frame_y(f) + need.y_bytes, &out);
}

static int
last(void)
{
	return ops->frame(&d, 0, 0, VCODEC_LAST, 0, 0, &out);
}

/* the shown picture is the one with this number and tag, whole, and its frame is free */
static bool
showed(uint32_t poc, uint32_t tag)
{
	uint32_t first = 0, end4 = 0, c0 = 0, c1 = 0;

	if (!out.shown || out.damaged || out.tag != tag || out.y < FRAMES_BASE || ops->holds(&d, out.y)) {
		return false;
	}
	memcpy(&first, mem_at(out.y, 4), 4);
	memcpy(&end4, mem_at(out.y + need.y_bytes - 4, 4), 4);
	memcpy(&c0, mem_at(out.y + need.y_bytes, 4), 4);
	memcpy(&c1, mem_at(out.y + need.y_bytes + need.uv_bytes - 4, 4), 4);
	return first == poc && end4 == poc && c0 == poc && c1 == poc;
}

/* I P B B P B B: decoded 0 3 1 2 6 4 5, shown 0..6 */
static void
plays(uint32_t codec, uint32_t format)
{
	static const uint32_t order[7] = { 0, 3, 1, 2, 6, 4, 5 };
	uint32_t next = 0, turns = 0;
	int f = 0;

	CHECK(begin("a stream", config(codec, format), header(format == VCODEC_P010 ? 10 : 8)) == VCODEC_OK);
	CHECK(need.width == 640 && need.height == 368 && need.crop_x == 2 && need.crop_y == 6 && need.crop_w == 634 && need.crop_h == 360);
	CHECK(need.stride == (format == VCODEC_P010 ? 1280u : 640u) && need.rows == 368 && need.frames == 5);
	CHECK(need.y_bytes == need.stride * 368 && need.uv_bytes == need.y_bytes / 2);
	CHECK(M.registered == 5);
	for (uint32_t i = 0; i < 7; i++) {
		while (ops->holds(&d, frame_y(f))) {
			f = (f + 1) % (int)need.frames;
		}
		CHECK(unit(order[i], 100 + order[i], i == 0 ? VCODEC_SYNC : 0, f) == VCODEC_OK);
		CHECK(out.taken == ops->holds(&d, frame_y(f)));
		if (out.shown) {
			CHECK(showed(next, 100 + next));
			next++;
		}
	}
	CHECK(next == 5);
	do {
		CHECK(last() == VCODEC_OK && !out.taken);
		if (out.shown) {
			CHECK(showed(next, 100 + next));
			next++;
		}
	} while (!out.finished && ++turns < 10);
	CHECK(next == 7 && out.finished && turns == 2);
	CHECK(last() == VCODEC_E_STATE);
	CHECK(d.n_in == 7 && d.n_out == 7 && d.n_damaged == 0 && d.n_errors == 0);
	end();
	CHECK(ops->close(&d) == VCODEC_OK);
}

static void
decode_order(void)
{
	struct vcodec_dec_config c = config(VCODEC_HEVC, VCODEC_NV12);

	c.decode_order = true;
	CHECK(begin("decode order", c, header(8)) == VCODEC_OK);
	CHECK(unit(0, 1, VCODEC_SYNC, 0) == VCODEC_OK && showed(0, 1) && !out.taken);
	CHECK(unit(4, 2, 0, 0) == VCODEC_OK && showed(4, 2));
	CHECK(unit(2, 3, 0, 1) == VCODEC_OK && showed(2, 3));
	end();
}

static void
refusals(void)
{
	struct vcodec_dec_config c;
	struct hdr h;

	fresh("open");
	c = config(VCODEC_VP9, VCODEC_NV12);
	CHECK(ops->open(&d, &c) == VCODEC_E_NOTSUP);
	c = config(VCODEC_AV1, VCODEC_NV12);
	CHECK(ops->open(&d, &c) == VCODEC_E_NOTSUP);
	c = config(VCODEC_HEVC, VCODEC_FORMATS);
	CHECK(ops->open(&d, &c) == VCODEC_E_NOTSUP);
	c = config(VCODEC_HEVC, VCODEC_NV12);
	c.stream_bytes = W6_STREAM_MIN - 4096;
	CHECK(ops->open(&d, &c) == VCODEC_E_ARG);
	c = config(VCODEC_HEVC, VCODEC_NV12);
	c.base += 16;
	CHECK(ops->open(&d, &c) == VCODEC_E_ARG);
	c = config(VCODEC_HEVC, VCODEC_NV12);
	c.base -= 0x100000000ull;               /* another 4 GB window than the scratch memory's */
	CHECK(ops->open(&d, &c) == VCODEC_E_ARG);
	c = config(VCODEC_HEVC, VCODEC_NV12);
	c.bytes = chip.work_dec;
	CHECK(ops->open(&d, &c) == VCODEC_E_NOMEM);
	b.info.std1 = W6_STD1_H264_DEC;
	c = config(VCODEC_HEVC, VCODEC_NV12);
	CHECK(ops->open(&d, &c) == VCODEC_E_NOTSUP);
	CHECK(ops->header(&d, 16, NULL, &need) == VCODEC_E_STATE && !M.open);
	end();

	fresh("open twice");
	c = config(VCODEC_HEVC, VCODEC_NV12);
	CHECK(ops->open(&d, &c) == VCODEC_OK && ops->open(&d, &c) == VCODEC_E_STATE);
	CHECK(unit(0, 0, VCODEC_SYNC, 0) == VCODEC_E_STATE && ops->flush(&d) == VCODEC_E_STATE);
	CHECK(ops->header(&d, 0, NULL, &need) == VCODEC_E_ARG);
	CHECK(ops->header(&d, W6_STREAM_MIN - 1023, NULL, &need) == VCODEC_E_TOOBIG);
	end();

	fresh("an instance refused");
	M.refuse_cmd = W6_CMD_CREATE;
	M.refuse_why = W6_WHY_MEMORY;
	M.refuse_times = 1;
	CHECK(ops->open(&d, &c) == VCODEC_E_STREAM && b.why == W6_WHY_MEMORY && d.state == W6D_CLOSED);
	end();

	fresh("an instance past the last");
	M.id_next = 32;
	CHECK(ops->open(&d, &c) == VCODEC_E_DEAD && ops->dead(&d) && ops->close(&d) == VCODEC_E_DEAD);

	c = config(VCODEC_HEVC, VCODEC_NV12);
#define HEADER(what, field, value, answer) \
	h = header(8); h.field = (value); CHECK(begin(what, c, h) == (answer)); CHECK(M.registered == 0); end()
	HEADER("a header refused", refuse, 1, VCODEC_E_STREAM);
	HEADER("no header", magic, 0, VCODEC_E_STREAM);
	HEADER("4:2:2", chroma, 2, VCODEC_E_NOTSUP);
	HEADER("ten bits into eight", depth, 10, VCODEC_E_NOTSUP);
	HEADER("too wide", width, 4112, VCODEC_E_NOTSUP);
	HEADER("too small", height, 48, VCODEC_E_NOTSUP);
	HEADER("no pictures", refs, 0, VCODEC_E_STREAM);
	HEADER("too many pictures", refs, 32, VCODEC_E_STREAM);
	HEADER("too much reordering", reorder, 17, VCODEC_E_STREAM);
#undef HEADER
	h = header(8);
	h.width = 1920;
	h.height = 1088;
	h.refs = 16;
	CHECK(begin("more pictures than fit", c, h) == VCODEC_E_NOMEM && M.registered == 0);
	end();
	h = header(8);
	h.crop_l = 600;
	h.crop_r = 40;
	probe = (struct vcodec_info){ 0 };
	fresh("nothing left of the width");
	CHECK(ops->open(&d, &c) == VCODEC_OK && ops->header(&d, put(&h, sizeof(h)), NULL, &need) == VCODEC_E_STREAM);
	end();
	h = header(8);
	h.crop_b = 362;
	fresh("nothing left of the height");
	CHECK(ops->open(&d, &c) == VCODEC_OK && ops->header(&d, put(&h, sizeof(h)), NULL, &need) == VCODEC_E_STREAM);
	end();

	/* the two readers of the header have to agree on every part of the crop */
	for (int part = 0; part < 4; part++) {
		fresh("two readings");
		h = header(8);
		probe = (struct vcodec_info){ .shown_width = 634, .crop_left = 2, .shown_height = 360, .crop_top = 6 };
		*(part == 0 ? &probe.shown_width : part == 1 ? &probe.shown_height : part == 2 ? &probe.crop_left : &probe.crop_top) += 2;
		CHECK(ops->open(&d, &c) == VCODEC_OK && ops->header(&d, put(&h, sizeof(h)), &probe, &need) == VCODEC_E_STREAM);
		CHECK(said[0] != 0);
		end();
	}

	fresh("a picture of its own refused");
	h = header(8);
	CHECK(ops->open(&d, &c) == VCODEC_OK);
	M.refuse_cmd = W6_CMD_SET_FB;
	M.refuse_why = W6_WHY_MEMORY;
	M.refuse_times = 1;
	CHECK(ops->header(&d, put(&h, sizeof(h)), NULL, &need) == VCODEC_E_STREAM);
	CHECK(ops->header(&d, put(&h, sizeof(h)), NULL, &need) == VCODEC_E_STATE);
	end();
}

static void
frames(void)
{
	struct au au = { AU_MAGIC, 0, 1, 0 };
	uint64_t y = frame_y(0), uv;
	struct hdr h = header(8);

	CHECK(begin("frames that cannot be", config(VCODEC_H264, VCODEC_NV12), h) == VCODEC_OK);
	uv = y + need.y_bytes;
#define FRAME(a, c, answer) CHECK(ops->frame(&d, put(&au, sizeof(au)), 1, VCODEC_SYNC, (a), (c), &out) == (answer) && (out.taken == ((answer) == VCODEC_OK)))
	FRAME(y + 16, uv, VCODEC_E_ARG);
	FRAME(y, uv + 16, VCODEC_E_ARG);
	FRAME(0, uv, VCODEC_E_ARG);
	FRAME(y - 0x100000000ull, uv, VCODEC_E_ARG);
	FRAME(y, uv + 0x100000000ull, VCODEC_E_ARG);
	FRAME(y, uv - 32, VCODEC_E_ARG);                                /* the planes on each other */
	FRAME(SESSION_BASE + SESSION_BYTES - 4096, uv, VCODEC_E_ARG);   /* over the session's own memory */
	FRAME(y, SESSION_BASE + 0x1000, VCODEC_E_ARG);
	CHECK(ops->frame(&d, 0, 1, 0, y, uv, &out) == VCODEC_E_ARG);
	CHECK(ops->frame(&d, 16, 1, VCODEC_LAST, y, uv, &out) == VCODEC_E_ARG);
	CHECK(M.violations == 0 && d.n_in == 0);
	FRAME(y, uv, VCODEC_OK);
	FRAME(y, uv, VCODEC_E_BUSY);
	CHECK(ops->holds(&d, y) && !ops->holds(&d, y + 0x100000000ull) && !ops->holds(&d, 0) && !ops->holds(&d, frame_y(1)));
#undef FRAME
	end();

	/* 16 pictures of reordering: more frames than the block is ever lent are not lent */
	h.reorder = 16;
	h.width = 320;
	h.height = 192;
	h.crop_l = h.crop_r = h.crop_t = h.crop_b = 0;
	CHECK(begin("every frame held", config(VCODEC_H264, VCODEC_NV12), h) == VCODEC_OK && need.frames == 19);
	M.hdr.reorder = 100;                    /* a firmware that gives nothing back */
	for (int i = 0; i < 24; i++) {
		CHECK(unit((uint32_t)i, 0, i == 0, i) == VCODEC_OK && out.taken && !out.shown);
	}
	CHECK(unit(24, 0, 0, 24) == VCODEC_E_FULL && !out.taken);
	end();
}

static void
errors(void)
{
	struct vcodec_dec_config c = config(VCODEC_HEVC, VCODEC_NV12);
	struct hdr h = header(8);

	h.reorder = 0;
	CHECK(begin("before the first sync frame", c, h) == VCODEC_OK);
	CHECK(unit(1, 1, 0, 0) == VCODEC_OK && out.shown && out.damaged && out.y == frame_y(0) && d.n_damaged == 1);
	CHECK(unit(2, 2, VCODEC_SYNC, 0) == VCODEC_OK && showed(2, 2));
	CHECK(unit(3, 3, 0, 0) == VCODEC_OK && showed(3, 3));

	current = "refused";
	CHECK(bad_unit(4, 4, 0, 0, AU_REFUSED) == VCODEC_E_STREAM && !out.shown && out.taken && d.n_errors == 1);
	CHECK(unit(5, 5, 0, 1) == VCODEC_OK && out.shown && out.damaged);
	CHECK(unit(6, 6, VCODEC_SYNC, 2) == VCODEC_OK && showed(6, 6));

	current = "failed";
	CHECK(bad_unit(7, 7, 0, 3, AU_FAILED) == VCODEC_E_STREAM && b.why == 0x4001 && d.n_errors == 2);
	CHECK(unit(8, 8, 0, 4) == VCODEC_OK && out.shown && out.damaged);
	CHECK(unit(9, 9, VCODEC_SYNC, 5) == VCODEC_OK && showed(9, 9));

	current = "concealed";
	CHECK(bad_unit(10, 10, 0, 6, AU_CONCEALED) == VCODEC_OK && out.shown && out.damaged && d.n_errors == 3);
	CHECK(unit(11, 11, 0, 7) == VCODEC_OK && out.shown && out.damaged);
	CHECK(bad_unit(12, 12, VCODEC_SYNC, 8, AU_CONCEALED) == VCODEC_OK && out.damaged);
	CHECK(unit(13, 13, 0, 9) == VCODEC_OK && out.damaged);
	CHECK(unit(14, 14, VCODEC_SYNC, 10) == VCODEC_OK && showed(14, 14));

	current = "no frame of its own";
	CHECK(bad_unit(15, 15, 0, 11, AU_NO_FRAME) == VCODEC_OK && !out.shown);
	CHECK(unit(16, 16, 0, 12) == VCODEC_OK && out.damaged);
	CHECK(unit(17, 17, VCODEC_SYNC, 13) == VCODEC_OK && showed(17, 17));

	current = "too large";
	CHECK(ops->frame(&d, W6_STREAM_MIN - 1023, 18, 0, frame_y(14), frame_y(14) + need.y_bytes, &out) == VCODEC_E_TOOBIG && !out.taken);
	CHECK(unit(19, 19, 0, 14) == VCODEC_OK && out.damaged);
	CHECK(unit(20, 20, VCODEC_SYNC, 15) == VCODEC_OK && showed(20, 20));

	current = "a frame refused";
	M.refuse_cmd = W6_CMD_DEC_SET_DISP;
	M.refuse_why = W6_WHY_COMMAND;
	M.refuse_times = 1;
	CHECK(unit(21, 21, 0, 16) == VCODEC_E_STREAM && !out.taken && !ops->holds(&d, frame_y(16)));
	CHECK(unit(22, 22, 0, 16) == VCODEC_OK && out.damaged);
	end();

	CHECK(begin("let go of unseen", c, h) == VCODEC_OK);
	CHECK(bad_unit(0, 0, VCODEC_SYNC, 0, AU_RELEASE) == VCODEC_OK && !out.shown && !out.taken && !ops->holds(&d, frame_y(0)));
	CHECK(unit(1, 1, 0, 0) == VCODEC_OK && showed(1, 1));
	end();
}

static void
endings(void)
{
	static const struct { const char *name; uint32_t what; int answer; } bad[] = {
		{ "a new size", AU_RESIZE, VCODEC_E_RESIZED }, { "decoded into nobody's frame", AU_ODD_DECODED, VCODEC_E_BROKEN },
		{ "shown from nobody's frame", AU_ODD_SHOWN, VCODEC_E_BROKEN }, { "shown from an empty frame", AU_ODD_EMPTY, VCODEC_E_BROKEN },
		{ "too many let go of", AU_RELEASE_MANY, VCODEC_E_BROKEN },
	};
	struct vcodec_dec_config c = config(VCODEC_H264, VCODEC_NV12);

	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK(begin(bad[i].name, c, header(8)) == VCODEC_OK);
		CHECK(bad_unit(0, 0, VCODEC_SYNC, 0, bad[i].what) == bad[i].answer);
		CHECK(unit(1, 1, VCODEC_SYNC, 1) == VCODEC_E_STATE && last() == VCODEC_E_STATE);
		end();
		CHECK(ops->open(&d, &c) == VCODEC_OK);
		end();
	}

	CHECK(begin("no interrupt", c, header(8)) == VCODEC_OK);
	CHECK(bad_unit(0, 0, VCODEC_SYNC, 0, AU_HANG) == VCODEC_E_DEAD && ops->dead(&d));
	CHECK(out.taken && ops->holds(&d, frame_y(0)));                 /* the block may still write there */
	CHECK(unit(1, 1, VCODEC_SYNC, 1) == VCODEC_E_DEAD && ops->flush(&d) == VCODEC_E_DEAD && ops->close(&d) == VCODEC_E_DEAD);
	CHECK(ops->holds(&d, frame_y(0)) && ops->open(&d, &c) == VCODEC_E_DEAD);

	CHECK(begin("an instance it keeps", c, header(8)) == VCODEC_OK && !ops->dead(&d));
	M.refuse_cmd = W6_CMD_DESTROY;
	M.refuse_why = W6_WHY_COMMAND;
	M.refuse_times = 1;
	CHECK(ops->close(&d) == VCODEC_E_DEAD && ops->dead(&d));
}

static void
flush(void)
{
	struct vcodec_dec_config c = config(VCODEC_HEVC, VCODEC_P010);

	CHECK(begin("flush", c, header(10)) == VCODEC_OK);
	CHECK(unit(0, 0, VCODEC_SYNC, 0) == VCODEC_OK && unit(4, 4, 0, 1) == VCODEC_OK && ops->holds(&d, frame_y(1)));
	CHECK(ops->flush(&d) == VCODEC_OK && !ops->holds(&d, frame_y(0)) && !ops->holds(&d, frame_y(1)));
	CHECK(unit(8, 8, 0, 0) == VCODEC_OK && unit(9, 9, 0, 1) == VCODEC_OK && unit(10, 10, 0, 2) == VCODEC_OK);
	CHECK(out.shown && out.damaged && out.tag == 8);                /* no sync frame since */
	CHECK(ops->flush(&d) == VCODEC_OK);
	CHECK(unit(20, 20, VCODEC_SYNC, 0) == VCODEC_OK && unit(21, 21, 0, 1) == VCODEC_OK && unit(22, 22, 0, 2) == VCODEC_OK);
	CHECK(showed(20, 20));
	end();

	CHECK(begin("a flush refused", c, header(10)) == VCODEC_OK);
	M.refuse_cmd = W6_CMD_FLUSH;
	M.refuse_why = W6_WHY_COMMAND;
	M.refuse_times = 1;
	CHECK(ops->flush(&d) == VCODEC_E_BROKEN && unit(0, 0, VCODEC_SYNC, 0) == VCODEC_E_STATE);
	end();
}

int
main(void)
{
	plays(VCODEC_H264, VCODEC_NV12);
	plays(VCODEC_HEVC, VCODEC_NV12);
	plays(VCODEC_H264, VCODEC_P010);
	plays(VCODEC_HEVC, VCODEC_P010);
	decode_order();
	refusals();
	frames();
	errors();
	endings();
	flush();
	return finish("wave6-dec");
}
