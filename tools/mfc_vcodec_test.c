// SPDX-License-Identifier: MIT-0
/*
 * tools/mfc_vcodec_test.c: the S9's codec behind the shared interface (drivers/media/mfc/hakios.mfc_vcodec.h), against
 * the model firmware the session itself is tested with (tools/mfc-session/model.c; tools/mfc_session_test.c says what
 * that model is, and is not). Everything here goes through mfc_vcodec_ops, as a client of the interface does; the
 * session's own rules are tools/mfc-session-test.sh's.
 */
#include "mfc-session/test.h"
#include "hakios.mfc_vcodec.h"

unsigned long checks, failed;
const char *current = "";
bool start_decode_order;
uint32_t start_codec;
#define OK(cond) CHECK(cond, "-")

static struct mfc_vcodec v;
static struct vcodec_need need;
static struct vcodec_shown out;
static const struct vcodec_dec_ops *ops = &mfc_vcodec_ops;

uint32_t
rnd(uint32_t n)
{
	return n == 0 ? 0 : 1 % n;
}

static void
fresh(const char *name)
{
	uint8_t *window = M.window;

	current = name;
	for (int f = 0; f < NFRAMES; f++) {
		free(M.plane0[f]);
		free(M.plane1[f]);
	}
	memset(&M, 0, sizeof(M));
	M.window = window != NULL ? window : malloc(WINDOW_BYTES);
	memset(M.window, 0x33, WINDOW_BYTES);
	close_refused = close_silent = false;
	memset(&v, 0, sizeof(v));
	v.io = io;
}

static struct vcodec_dec_config
config(uint32_t codec)
{
	start_codec = codec == VCODEC_HEVC ? MFC_STREAM_HEVC : MFC_STREAM_H264;
	return (struct vcodec_dec_config){ .codec = codec, .format = VCODEC_NV12, .base = WINDOW_BASE, .bytes = WINDOW_BYTES,
		.stream_bytes = 1u << 20 };
}

static uint32_t
put(const void *what, uint32_t bytes)
{
	uint64_t at = 0;
	uint32_t room = ops->stream(&v, &at);

	OK(room == (1u << 20) - MFC_STREAM_PAD && at >= WINDOW_BASE && at + room <= (uint64_t)WINDOW_BASE + WINDOW_BYTES);
	memcpy(M.window + (at - WINDOW_BASE), what, bytes);
	return bytes;
}

static struct hdr
header(void)
{
	return (struct hdr){ .magic = HDR_MAGIC, .width = 640, .height = 368, .crop_l = 2, .crop_r = 4, .crop_t = 6, .crop_b = 2, .dpb = 4,
		.reorder = 2, .refs = 3, .scratch = 300000, .mv_count = 5 };
}

static int
begin(const char *name, uint32_t codec, bool decode_order)
{
	struct vcodec_dec_config c = config(codec);
	struct hdr h = header();
	struct vcodec_info probe = { .codec = codec, .width = 640, .height = 368, .shown_width = 634, .shown_height = 360, .crop_left = 2,
		.crop_top = 6, .depth = 8, .chroma = 1, .frames = 4 };
	int e;

	fresh(name);
	c.decode_order = decode_order;
	if ((e = ops->open(&v, &c)) != VCODEC_OK || (e = ops->header(&v, put(&h, sizeof(h)), &probe, &need)) != VCODEC_OK) {
		return e;
	}
	for (int f = 0; f < NFRAMES; f++) {
		M.plane0[f] = calloc(1, need.y_bytes);
		M.plane1[f] = calloc(1, need.uv_bytes);
	}
	M.plane0_bytes = need.y_bytes;
	M.plane1_bytes = need.uv_bytes;
	return VCODEC_OK;
}

static void
end(void)
{
	OK(ops->close(&v) == VCODEC_OK && !M.open && v.s.state == MFC_S_CLOSED);
	CHECK(M.violations == 0, "%s", M.why);
}

static int
unit(uint32_t type, uint32_t poc, uint32_t tag, uint32_t what, int f)
{
	struct au au = { AU_MAGIC, type, poc, what };

	return ops->frame(&v, put(&au, sizeof(au)), tag, type == AU_IDR ? VCODEC_SYNC : 0, frame_y(f), frame_uv(f), &out);
}

static int
free_frame(void)
{
	int f = 0;

	while (ops->holds(&v, frame_y(f))) {
		f++;
	}
	return f;
}

static bool
showed(uint32_t tag)
{
	int f = frame_at((uint32_t)out.y);

	return out.shown && !out.damaged && out.tag == tag && f >= 0 && frame_is(f, need.y_bytes, need.uv_bytes, tag, true);
}

static void
plays(uint32_t codec)
{
	static const uint32_t order[7] = { 0, 3, 1, 2, 6, 4, 5 };
	uint32_t next = 0, turns = 0;

	OK(begin("a stream", codec, false) == VCODEC_OK);
	OK(need.width == 640 && need.height == 368 && need.crop_x == 2 && need.crop_y == 6 && need.crop_w == 634 && need.crop_h == 360);
	OK(need.stride == 640 && need.y_bytes >= 640 * 368 && need.uv_bytes >= 640 * 184 && need.y_bytes <= 640 * need.rows &&
	    need.uv_bytes <= 640 * need.rows / 2);
	OK(need.frames == v.s.slots && need.frames >= 4);
	for (uint32_t i = 0; i < 7; i++) {
		int f = free_frame();

		OK(unit(i == 0 ? AU_IDR : order[i] % 3 == 0 ? AU_REF : AU_NONREF, order[i], 100 + order[i], 0, f) == VCODEC_OK);
		OK(out.taken && !out.finished);
		if (out.shown) {
			OK(showed(100 + next));
			next++;
		}
	}
	OK(next >= 4);
	do {
		int f = free_frame();

		OK(ops->frame(&v, 0, 0, VCODEC_LAST, frame_y(f), frame_uv(f), &out) == VCODEC_OK);
		if (out.shown) {
			OK(showed(100 + next));
			next++;
		}
	} while (!out.finished && ++turns < 20);
	OK(next == 7 && out.finished);
	OK(unit(AU_IDR, 0, 1, 0, 40) == VCODEC_E_STATE);
	end();
	OK(ops->close(&v) == VCODEC_OK);
}

static void
refusals(void)
{
	struct vcodec_dec_config c = config(VCODEC_H264);
	struct hdr h = header();
	struct vcodec_info probe = { .codec = VCODEC_H264, .width = 640, .height = 368, .shown_width = 634, .shown_height = 360, .crop_left = 2,
		.crop_top = 6, .depth = 10, .chroma = 1 };

	fresh("open");
	c.codec = VCODEC_AV1;
	OK(ops->open(&v, &c) == VCODEC_E_NOTSUP);
	c = config(VCODEC_H264);
	c.format = VCODEC_P010;
	OK(ops->open(&v, &c) == VCODEC_E_NOTSUP);
	c = config(VCODEC_H264);
	c.stream_bytes = WINDOW_BYTES;
	OK(ops->open(&v, &c) == VCODEC_E_NOMEM || ops->open(&v, &c) == VCODEC_E_ARG);
	c = config(VCODEC_H264);
	OK(ops->header(&v, 16, NULL, &need) == VCODEC_E_STATE && !M.open);
	OK(ops->open(&v, &c) == VCODEC_OK && ops->open(&v, &c) == VCODEC_E_STATE && M.n_cmds == 1);
	OK(ops->header(&v, put(&h, sizeof(h)), &probe, &need) == VCODEC_E_NOTSUP);
	probe.depth = 8;
	probe.chroma = 2;
	OK(ops->header(&v, put(&h, sizeof(h)), &probe, &need) == VCODEC_E_NOTSUP && M.n_cmds == 1);
	probe.chroma = 1;
	OK(ops->flush(&v) == VCODEC_E_NOTSUP);
	OK(ops->header(&v, 1u << 20, &probe, &need) != VCODEC_OK && !M.header);
	end();

	/* the firmware's reading has to be the processor's, in every part of the crop */
	for (int part = 0; part < 4; part++) {
		fresh("two readings");
		probe = (struct vcodec_info){ .codec = VCODEC_H264, .width = 640, .height = 368, .shown_width = 634, .shown_height = 360,
			.crop_left = 2, .crop_top = 6, .depth = 8, .chroma = 1 };
		*(part == 0 ? &probe.shown_width : part == 1 ? &probe.shown_height : part == 2 ? &probe.crop_left : &probe.crop_top) += 2;
		OK(ops->open(&v, &c) == VCODEC_OK && ops->header(&v, put(&h, sizeof(h)), &probe, &need) != VCODEC_OK);
		end();
	}
	fresh("no reading of the processor's");
	OK(ops->open(&v, &c) == VCODEC_OK && ops->header(&v, put(&h, sizeof(h)), NULL, &need) == VCODEC_OK && need.crop_w == 634);
	end();
}

static void
frames(void)
{
	OK(begin("frames", VCODEC_H264, false) == VCODEC_OK);
	struct au au = { AU_MAGIC, AU_IDR, 0, 0 };

	OK(ops->frame(&v, put(&au, sizeof(au)), 1, VCODEC_SYNC, frame_y(0) + 0x100000000ull, frame_uv(0), &out) == VCODEC_E_ARG && !out.taken);
	OK(ops->frame(&v, sizeof(au), 1, VCODEC_SYNC, frame_y(0), frame_uv(0) + 0x100000000ull, &out) == VCODEC_E_ARG && !out.shown);
	OK(ops->frame(&v, sizeof(au), 1, VCODEC_SYNC, frame_y(0) + 1, frame_uv(0), &out) == VCODEC_E_ARG && !out.taken);
	OK(ops->frame(&v, 1u << 20, 1, VCODEC_SYNC, frame_y(0), frame_uv(0), &out) == VCODEC_E_TOOBIG && !out.taken && out.y == 0);
	OK(!ops->holds(&v, frame_y(0)));
	OK(unit(AU_IDR, 0, 1, 0, 0) == VCODEC_OK && ops->holds(&v, frame_y(0)) && !ops->holds(&v, frame_y(1)));
	OK(!ops->holds(&v, frame_y(0) + 0x100000000ull));
	OK(unit(AU_REF, 1, 2, 0, 0) == VCODEC_E_BUSY);
	end();

	OK(begin("decode order", VCODEC_HEVC, true) == VCODEC_OK);
	OK(unit(AU_IDR, 0, 1, 0, 0) == VCODEC_OK && showed(1));
	OK(unit(AU_REF, 4, 2, 0, 1) == VCODEC_OK && showed(2));
	OK(unit(AU_REF, 2, 3, 0, 2) == VCODEC_OK && showed(3));
	OK(unit(AU_NONREF, 3, 4, 0, 3) == VCODEC_OK && showed(4));
	OK(ops->holds(&v, frame_y(2)) && !ops->holds(&v, frame_y(3)));  /* a reference is, a shown picture nothing leans on is not */
	struct vcodec_dec_config c = config(VCODEC_HEVC);

	OK(ops->open(&v, &c) == VCODEC_E_STATE);
	end();
}

static void
errors(void)
{
	OK(begin("refused, and on", VCODEC_H264, true) == VCODEC_OK);
	OK(unit(AU_IDR, 0, 1, 0, 0) == VCODEC_OK && showed(1));
	OK(unit(AU_REF, 1, 2, AU_REFUSED, 1) == VCODEC_E_STREAM);
	OK(unit(AU_REF, 2, 3, 0, 2) == VCODEC_OK && out.shown && out.damaged);
	OK(unit(AU_IDR, 0, 4, 0, 3) == VCODEC_OK && showed(4) && !ops->dead(&v));
	end();

	OK(begin("a new size", VCODEC_H264, false) == VCODEC_OK);
	OK(unit(AU_IDR, 0, 1, AU_RESIZE, 0) == VCODEC_E_RESIZED && unit(AU_IDR, 0, 2, 0, 1) == VCODEC_E_STATE);
	end();

	OK(begin("no answer", VCODEC_H264, false) == VCODEC_OK);
	OK(unit(AU_IDR, 0, 1, AU_HANG, 0) == VCODEC_E_DEAD && ops->dead(&v));
	struct vcodec_dec_config c = config(VCODEC_H264);

	OK(unit(AU_IDR, 0, 1, 0, 1) == VCODEC_E_DEAD && ops->open(&v, &c) == VCODEC_E_DEAD && ops->close(&v) == VCODEC_E_DEAD);

	fresh("a table");
	OK(vcodec_cap_find(&mfc_vcodec_caps, VCODEC_H264, false, VCODEC_NV12, 3840, 2160, NULL) != NULL);
	OK(vcodec_cap_find(&mfc_vcodec_caps, VCODEC_HEVC, false, VCODEC_NV12, 16, 16, NULL) != NULL);
	OK(vcodec_cap_find(&mfc_vcodec_caps, VCODEC_HEVC, false, VCODEC_P010, 1920, 1080, NULL) == NULL);
	OK(vcodec_cap_find(&mfc_vcodec_caps, VCODEC_H264, true, VCODEC_NV12, 1920, 1080, NULL) == NULL);
	OK(vcodec_cap_find(&mfc_vcodec_caps, VCODEC_H264, false, VCODEC_NV12, MFC_STREAM_MAX_SIDE + 1, 1080, NULL) == NULL);
	/* what the session never says on the paths above */
	OK(mfc_vcodec_err(&v.s, ENOSPC) == VCODEC_E_FULL && mfc_vcodec_err(&v.s, ENOMEM) == VCODEC_E_NOMEM);
	OK(mfc_vcodec_err(&v.s, EIO) == VCODEC_E_BROKEN && mfc_vcodec_err(&v.s, EBUSY) == VCODEC_E_STATE);
}

int
main(void)
{
	plays(VCODEC_H264);
	plays(VCODEC_HEVC);
	refusals();
	frames();
	errors();
	fresh("");
	free(M.window);
	printf("mfc-vcodec: %lu checks, %lu failed\n", checks, failed);
	return failed != 0;
}
