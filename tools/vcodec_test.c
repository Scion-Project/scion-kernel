// SPDX-License-Identifier: MIT-0
/* tools/vcodec_test.c: drivers/media/codec/hakios.vcodec.h, what the interface itself decides */
#include <stdio.h>
#include <string.h>
#include "hakios.vcodec.h"

static unsigned long checks, failed;
#define CHECK(cond) do { checks++; if (!(cond)) { failed++; if (failed < 30) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } } while (0)

static const struct vcodec_cap rows[] = {
	{ VCODEC_H264, false, 1u << VCODEC_NV12, 64, 32, 1920, 1088 },
	{ VCODEC_HEVC, false, 1u << VCODEC_NV12 | 1u << VCODEC_P010, 64, 64, 4096, 2304 },
	{ VCODEC_HEVC, false, 1u << VCODEC_NV12, 64, 64, 8192, 4320 },  /* the same codec, larger, and eight bits alone */
	{ VCODEC_H264, true, 1u << VCODEC_NV12, 256, 128, 4096, 2304 },
};
static const struct vcodec_caps caps = { "a block", rows, 4 };

static void
abilities(void)
{
	const char *why = NULL;

	CHECK(vcodec_cap_find(&caps, VCODEC_H264, false, VCODEC_NV12, 64, 32, &why) == &rows[0] && why == NULL);
	CHECK(vcodec_cap_find(&caps, VCODEC_H264, false, VCODEC_NV12, 1920, 1088, NULL) == &rows[0]);
	CHECK(vcodec_cap_find(&caps, VCODEC_H264, true, VCODEC_NV12, 1920, 1088, NULL) == &rows[3]);
	CHECK(vcodec_cap_find(&caps, VCODEC_HEVC, false, VCODEC_NV12, 7680, 4320, NULL) == &rows[2]);
	CHECK(vcodec_cap_find(&caps, VCODEC_HEVC, false, VCODEC_P010, 4096, 2304, NULL) == &rows[1]);
#define NOT(codec, encode, format, w, h, text) \
	why = NULL; CHECK(vcodec_cap_find(&caps, codec, encode, format, w, h, &why) == NULL && why != NULL && strstr(why, text) != NULL)
	NOT(VCODEC_AV1, false, VCODEC_NV12, 640, 480, "codec");
	NOT(VCODEC_HEVC, true, VCODEC_NV12, 640, 480, "codec");
	NOT(VCODEC_H264, false, VCODEC_P010, 640, 480, "format");
	NOT(VCODEC_H264, false, VCODEC_FORMATS, 640, 480, "format");
	NOT(VCODEC_H264, false, 40, 640, 480, "format");
	NOT(VCODEC_H264, false, VCODEC_NV12, 63, 480, "size");
	NOT(VCODEC_H264, false, VCODEC_NV12, 640, 31, "size");
	NOT(VCODEC_H264, false, VCODEC_NV12, 1921, 480, "size");
	NOT(VCODEC_H264, false, VCODEC_NV12, 640, 1089, "size");
#undef NOT
	CHECK(vcodec_cap_find(&caps, VCODEC_AV1, false, VCODEC_NV12, 640, 480, NULL) == NULL);
}

static bool
is(struct vcodec_layout l, uint32_t stride, uint32_t nrows)
{
	return l.stride == stride && l.rows == nrows && l.y_bytes == stride * nrows && l.uv_bytes == stride * nrows / 2;
}

static void
layouts(void)
{
	struct vcodec_layout l;

	CHECK(vcodec_layout_of(VCODEC_NV12, 1920, 1080, 32, 16, &l) && is(l, 1920, 1088));
	CHECK(vcodec_layout_of(VCODEC_NV12, 1928, 1080, 64, 2, &l) && is(l, 1984, 1080));
	CHECK(vcodec_layout_of(VCODEC_P010, 1920, 1080, 256, 32, &l) && is(l, 3840, 1088));
	CHECK(vcodec_layout_of(VCODEC_P010, 1922, 1080, 256, 32, &l) && is(l, 4096, 1088));
	CHECK(vcodec_layout_of(VCODEC_NV12, 101, 99, 1, 2, &l) && is(l, 102, 100));
	CHECK(vcodec_layout_of(VCODEC_P010, 101, 99, 1, 2, &l) && is(l, 204, 100));
	CHECK(vcodec_layout_of(VCODEC_P010, 16384, 16384, 32, 16, &l) && is(l, 32768, 16384));
	CHECK(!vcodec_layout_of(VCODEC_P010, 16384, 16384, 65536, 32768, &l));
	CHECK(!vcodec_layout_of(VCODEC_FORMATS, 640, 480, 32, 16, &l));
	CHECK(!vcodec_layout_of(VCODEC_NV12, 0, 480, 32, 16, &l) && !vcodec_layout_of(VCODEC_NV12, 640, 0, 32, 16, &l));
	CHECK(!vcodec_layout_of(VCODEC_NV12, 16385, 480, 32, 16, &l) && !vcodec_layout_of(VCODEC_NV12, 640, 16385, 32, 16, &l));
	CHECK(!vcodec_layout_of(VCODEC_NV12, 640, 480, 0, 16, &l) && !vcodec_layout_of(VCODEC_NV12, 640, 480, 48, 16, &l));
	CHECK(!vcodec_layout_of(VCODEC_NV12, 640, 480, 32, 1, &l) && !vcodec_layout_of(VCODEC_NV12, 640, 480, 32, 6, &l));

	struct vcodec_info i = { .chroma = 1, .depth = 8 };

	CHECK(vcodec_format_for(&i) == VCODEC_NV12);
	i.depth = 10;
	CHECK(vcodec_format_for(&i) == VCODEC_P010);
	i.depth = 9;
	CHECK(vcodec_format_for(&i) == VCODEC_FORMATS);
	i.depth = 12;
	CHECK(vcodec_format_for(&i) == VCODEC_FORMATS);
	i.depth = 8;
	i.chroma = 2;
	CHECK(vcodec_format_for(&i) == VCODEC_FORMATS);
}

static void
encoders(void)
{
	const struct vcodec_enc_config good = { .codec = VCODEC_H264, .format = VCODEC_NV12, .width = 1280, .height = 720, .frame_rate = 30,
		.rate = VCODEC_RATE_VBR, .bitrate = 4000000, .max_bitrate = 4000000, .buffer_ms = 1000, .max_qp = 51 };
	struct vcodec_enc_config c = good;
	const char *w;

	CHECK(vcodec_enc_config_wrong(&caps, &c) == NULL);
#define WRONG(change, text) c = good; change; w = vcodec_enc_config_wrong(&caps, &c); CHECK(w != NULL && strstr(w, text) != NULL)
#define RIGHT(change) c = good; change; CHECK(vcodec_enc_config_wrong(&caps, &c) == NULL)
	WRONG(c.codec = VCODEC_VP9, "codec");
	WRONG(c.format = VCODEC_P010, "format");
	WRONG(c.width = 128, "size");
	WRONG(c.width = 1281, "odd");
	WRONG(c.height = 721, "odd");
	WRONG(c.frame_rate = 0, "frame rate");
	WRONG(c.frame_rate = 961, "frame rate");
	RIGHT(c.frame_rate = 960);
	WRONG(c.rate = VCODEC_RATES, "rate control");
	WRONG(c.max_qp = 52, "rate control");
	WRONG((c.min_qp = 31, c.max_qp = 30), "rate control");
	WRONG(c.bitrate = 30, "bit rate that");
	WRONG(c.bitrate = c.max_bitrate = 1500000001u, "bit rate that");
	RIGHT(c.bitrate = c.max_bitrate = 1500000000u);
	WRONG(c.max_bitrate = 3999999, "largest");
	WRONG(c.max_bitrate = 1500000001u, "largest");
	RIGHT(c.max_bitrate = 0);
	WRONG(c.buffer_ms = 9, "buffer");
	WRONG(c.buffer_ms = 100001, "buffer");
	WRONG(c.level = 63, "level");
	RIGHT(c.level = 62);
	RIGHT((c.rate = VCODEC_RATE_QP, c.qp = 51, c.bitrate = 0, c.buffer_ms = 0));
	WRONG((c.rate = VCODEC_RATE_QP, c.max_qp = 40, c.qp = 41), "quantiser");
	WRONG((c.rate = VCODEC_RATE_QP, c.min_qp = 20, c.qp = 19), "quantiser");
#undef WRONG
#undef RIGHT
}

static void
names(void)
{
	for (int e = 0; e < VCODEC_ERRS; e++) {
		CHECK(vcodec_err_name(e) != NULL && strlen(vcodec_err_name(e)) > 3);
		for (int o = 0; o < e; o++) {
			CHECK(strcmp(vcodec_err_name(e), vcodec_err_name(o)) != 0);
		}
	}
	CHECK(strcmp(vcodec_err_name(VCODEC_ERRS), "?") == 0 && strcmp(vcodec_err_name(-1), "?") == 0);
	CHECK(strstr(vcodec_err_name(VCODEC_E_DEAD), "not answer") != NULL && strstr(vcodec_err_name(VCODEC_E_RESIZED), "size") != NULL);
}

int
main(void)
{
	abilities();
	layouts();
	encoders();
	names();
	printf("vcodec: %lu checks, %lu failed\n", checks, failed);
	return failed != 0;
}
