// SPDX-License-Identifier: MIT-0
/*
 * tools/vcodec_stream_test.c: drivers/media/codec/hakios.vcodec_stream.h over
 *   1. the starts of real streams of all four codecs (tools/vcodec/streams.h);
 *   2. AV1 and VP9 headers written here field by field, through every branch the encoders at hand do not take;
 *   3. both of them cut short at every byte and with every bit turned, each in a buffer of exactly its size, so that a
 *      read past the end is the sanitizer's to find.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.vcodec_stream.h"
#include "vcodec/streams.h"

static unsigned long checks, failed;
static const char *current = "";
#define CHECK(cond) do { checks++; if (!(cond)) { failed++; if (failed < 30) { printf("FAIL %s:%d [%s]: %s\n", __FILE__, __LINE__, current, #cond); } } } while (0)

static uint32_t seed = 1;
static uint32_t
rnd(uint32_t below)
{
	seed = seed * 1103515245u + 12345u;
	return (seed >> 8) % below;
}

/* ---- real streams ---- */

#define S(x)    #x, x, sizeof(x)
static const struct { const char *name; const uint8_t *p; size_t n; uint32_t codec, profile, level, width, height, depth, chroma, format; } real[] = {
	{ S(h264_8), VCODEC_H264, 100, 41, 656, 368, 8, 1, VCODEC_NV12 },
	{ S(h264_10), VCODEC_H264, 110, 30, 656, 368, 10, 1, VCODEC_P010 },
	{ S(hevc_8), VCODEC_HEVC, 1, 63, 648, 368, 8, 1, VCODEC_NV12 },
	{ S(hevc_10), VCODEC_HEVC, 2, 63, 648, 368, 10, 1, VCODEC_P010 },
	{ S(av1_8), VCODEC_AV1, 0, 1, 642, 362, 8, 1, VCODEC_NV12 },
	{ S(av1_10), VCODEC_AV1, 0, 1, 642, 362, 10, 1, VCODEC_P010 },
	{ S(av1_444), VCODEC_AV1, 1, 1, 642, 362, 8, 3, VCODEC_FORMATS },
	{ S(av1_rgb), VCODEC_AV1, 1, 1, 642, 362, 8, 3, VCODEC_FORMATS },
	{ S(av1_grey), VCODEC_AV1, 0, 1, 642, 362, 8, 0, VCODEC_FORMATS },
	{ S(vp9_8), VCODEC_VP9, 0, 0, 642, 362, 8, 1, VCODEC_NV12 },
	{ S(vp9_10), VCODEC_VP9, 2, 0, 642, 362, 10, 1, VCODEC_P010 },
	{ S(vp9_422), VCODEC_VP9, 1, 0, 642, 362, 8, 2, VCODEC_FORMATS },
	{ S(vp9_rgb), VCODEC_VP9, 1, 0, 642, 362, 8, 3, VCODEC_FORMATS },
};

static void
streams(void)
{
	for (size_t i = 0; i < sizeof(real) / sizeof(real[0]); i++) {
		struct vcodec_info v = { 0 };

		current = real[i].name;
		CHECK(vcodec_probe(real[i].codec, real[i].p, real[i].n, &v) == 0);
		CHECK(v.codec == real[i].codec && v.profile == real[i].profile && v.level == real[i].level);
		CHECK(v.width == real[i].width && v.height == real[i].height && v.shown_width == 642 && v.shown_height == 362);
		CHECK(v.crop_left == 0 && v.crop_top == 0 && v.depth == real[i].depth && v.chroma == real[i].chroma && v.interlaced == 0);
		CHECK(vcodec_format_for(&v) == real[i].format && v.frames >= 1 && v.frames <= 16);
		CHECK(real[i].codec < VCODEC_VP9 || v.frames == 8);
	}
	current = "not there";
	struct vcodec_info v;

	CHECK(vcodec_probe(VCODEC_AV1, av1_8, 2, &v) == MFC_STREAM_ENOENT && vcodec_probe(VCODEC_VP9, vp9_8, 0, &v) == MFC_STREAM_ENOENT);
	CHECK(vcodec_probe(VCODEC_CODECS, av1_8, sizeof(av1_8), &v) == MFC_STREAM_EINVAL);
	CHECK(vcodec_probe(VCODEC_HEVC, hevc_8 + 28 + 48, 10, &v) == MFC_STREAM_ENOENT);
}

/* ---- bits written ---- */

struct put {
	uint8_t p[4096];
	size_t at;
};

static void
w(struct put *o, uint32_t v, uint32_t n)
{
	while (n-- > 0) {
		if ((v >> n) & 1) {
			o->p[o->at >> 3] |= (uint8_t)(0x80 >> (o->at & 7));
		}
		o->at++;
	}
}

/* any value of n bits */
static uint32_t
any(struct put *o, uint32_t n)
{
	uint32_t v = rnd(1u << 16) << 16 | rnd(1u << 16);

	v = n == 32 ? v : v & ((1u << n) - 1);
	w(o, v, n);
	return v;
}

/* a random AV1 sequence header (5.5.1) with *v what is to be read of it */
static void
av1_header(struct put *o, struct vcodec_info *v)
{
	uint32_t reduced = rnd(4) == 0, bits, high, mono, subx = 1, suby = 1, hint;

	memset(o, 0, sizeof(*o));
	*v = (struct vcodec_info){ .codec = VCODEC_AV1, .profile = rnd(3) };
	w(o, v->profile, 3);
	w(o, reduced, 1);                                       /* still_picture: has to be 1 with the reduced header */
	w(o, reduced, 1);
	if (reduced) {
		v->level = any(o, 5);
	} else {
		uint32_t model = 0, delay_bits = 0, delays, points = rnd(32);

		if (any(o, 1)) {
			any(o, 32);
			any(o, 32);
			if (any(o, 1)) {
				uint32_t zeros = rnd(33);       /* uvlc() */

				w(o, 0, zeros);
				w(o, 1, 1);
				if (zeros < 32) {
					any(o, zeros);
				}
			}
			model = any(o, 1);
			if (model) {
				delay_bits = any(o, 5) + 1;
				any(o, 32);
				any(o, 10);
			}
		}
		delays = any(o, 1);
		w(o, points, 5);
		for (uint32_t i = 0; i <= points; i++) {
			uint32_t level;

			any(o, 12);
			level = any(o, 5);
			if (i == 0) {
				v->level = level;
			}
			if (level > 7) {
				any(o, 1);
			}
			if (model && any(o, 1)) {
				any(o, delay_bits);
				any(o, delay_bits);
				any(o, 1);
			}
			if (delays && any(o, 1)) {
				any(o, 4);
			}
		}
	}
	bits = rnd(16);
	w(o, bits, 4);
	w(o, rnd(16) | 15, 4);
	v->width = any(o, bits + 1) + 1;
	v->height = any(o, 16) + 1;
	if (!reduced && any(o, 1)) {
		any(o, 7);
	}
	any(o, 3);
	if (!reduced) {
		uint32_t screen;

		any(o, 4);
		hint = any(o, 1);
		if (hint) {
			any(o, 2);
		}
		screen = any(o, 1) ? 2 : any(o, 1);
		if (screen > 0 && !any(o, 1)) {
			any(o, 1);
		}
		if (hint) {
			any(o, 3);
		}
	}
	any(o, 3);
	/* color_config() */
	high = any(o, 1);
	v->depth = high ? 10 : 8;
	if (v->profile == 2 && high && any(o, 1)) {
		v->depth = 12;
	}
	mono = v->profile == 1 ? 0 : any(o, 1);
	if (any(o, 1)) {
		if (rnd(3) == 0 && !mono && v->profile != 0) {
			w(o, 1, 8);                             /* sRGB */
			w(o, 13, 8);
			w(o, 0, 8);
			v->chroma = 3;
			goto done;
		}
		w(o, 9, 8);
		any(o, 8);
		any(o, 8);
	}
	any(o, 1);
	if (mono) {
		v->chroma = 0;
		return;                                         /* no separate_uv_delta_q */
	}
	if (v->profile == 1) {
		subx = suby = 0;
	} else if (v->profile == 2) {
		suby = 0;
		if (v->depth == 12) {
			subx = any(o, 1);
			suby = subx ? any(o, 1) : 0;
		}
	}
	if (subx && suby) {
		any(o, 2);
	}
	v->chroma = subx && suby ? 1 : subx ? 2 : 3;
done:
	any(o, 1);
}

/* parse a copy in a buffer of exactly this size */
static int
parse(uint32_t codec, const uint8_t *p, size_t n, struct vcodec_info *v)
{
	uint8_t *copy = malloc(n != 0 ? n : 1);
	int e;

	memcpy(copy, p, n);
	e = codec == VCODEC_AV1 + 100 ? vcodec_av1_sequence(copy, n, v) : vcodec_probe(codec, copy, n, v);
	free(copy);
	return e;
}

static bool
same(const struct vcodec_info *a, const struct vcodec_info *b)
{
	return a->profile == b->profile && a->level == b->level && a->width == b->width && a->height == b->height &&
	    a->depth == b->depth && a->chroma == b->chroma && a->shown_width == b->width && a->shown_height == b->height;
}

static void
written_av1(void)
{
	static struct put o;
	struct vcodec_info want, got;

	current = "AV1 written here";
	for (uint32_t i = 0; i < 20000; i++) {
		size_t end;

		av1_header(&o, &want);
		end = o.at;                                     /* film_grain_params_present is the last bit */
		w(&o, 1, 1);
		CHECK(parse(VCODEC_AV1 + 100, o.p, (o.at + 7) / 8, &got) == 0 && same(&got, &want));
		/* a header that ends before its last bit is no header */
		if (end >= 8) {
			CHECK(parse(VCODEC_AV1 + 100, o.p, end / 8, &got) == MFC_STREAM_EINVAL);
		}
	}
	current = "AV1's profiles past the last";
	av1_header(&o, &want);
	o.p[0] |= 0xe0;
	CHECK(parse(VCODEC_AV1 + 100, o.p, sizeof(o.p), &got) == MFC_STREAM_EINVAL);
}

static void
written_vp9(void)
{
	static struct put o;
	struct vcodec_info got;

	current = "VP9 written here";
	for (uint32_t i = 0; i < 4000; i++) {
		uint32_t profile = rnd(4), depth = 8, chroma = 1, width, height, rgb = rnd(4) == 0;
		size_t end;

		memset(&o, 0, sizeof(o));
		w(&o, 2, 2);
		w(&o, profile & 1, 1);
		w(&o, profile >> 1, 1);
		if (profile == 3) {
			w(&o, 0, 1);
		}
		w(&o, 0, 2);
		any(&o, 2);
		w(&o, 0x498342, 24);
		if (profile >= 2) {
			depth = any(&o, 1) ? 12 : 10;
		}
		if (rgb) {
			w(&o, 7, 3);
			chroma = 3;
			if (profile & 1) {
				w(&o, 0, 1);
			}
		} else {
			w(&o, rnd(7), 3);
			any(&o, 1);
			if (profile & 1) {
				uint32_t subx = any(&o, 1), suby = any(&o, 1);

				w(&o, 0, 1);
				chroma = subx && suby ? 1 : subx ? 2 : 3;
			}
		}
		width = any(&o, 16) + 1;
		height = any(&o, 16) + 1;
		if (any(&o, 1)) {
			any(&o, 32);
		}
		end = o.at;
		if (rgb && !(profile & 1)) {
			CHECK(parse(VCODEC_VP9, o.p, 64, &got) == MFC_STREAM_EINVAL);
			continue;
		}
		CHECK(parse(VCODEC_VP9, o.p, (end + 7) / 8, &got) == 0);
		CHECK(got.profile == profile && got.depth == depth && got.chroma == chroma && got.width == width && got.height == height);
		CHECK(got.shown_width == width && got.shown_height == height && got.crop_left == 0);
		CHECK(parse(VCODEC_VP9, o.p, (end - 1) / 8, &got) == MFC_STREAM_EINVAL);
		if (profile == 3) {
			o.p[0] |= 0x08;         /* its reserved bit, and nothing else wrong */
			CHECK(parse(VCODEC_VP9, o.p, (end + 7) / 8, &got) == MFC_STREAM_EINVAL);
		}
	}
	uint8_t f[24];

	memcpy(f, vp9_8, sizeof(f));
	f[0] = 0x02;                    /* no frame marker */
	CHECK(vcodec_vp9_key(f, sizeof(f), &got) == MFC_STREAM_EINVAL);
	f[0] = 0x8a;                    /* show_existing_frame */
	CHECK(vcodec_vp9_key(f, sizeof(f), &got) == MFC_STREAM_ENOENT);
	f[0] = 0x86;                    /* not a key frame */
	CHECK(vcodec_vp9_key(f, sizeof(f), &got) == MFC_STREAM_ENOENT);
	f[0] = 0xb8;                    /* profile 3 and its reserved bit */
	CHECK(vcodec_vp9_key(f, sizeof(f), &got) == MFC_STREAM_EINVAL);
	memcpy(f, vp9_8, sizeof(f));
	f[2] ^= 1;                      /* the sync code */
	CHECK(vcodec_vp9_key(f, sizeof(f), &got) == MFC_STREAM_EINVAL);
}

static void
parts(void)
{
	uint8_t p[32] = { 0 };
	const uint8_t *payload = NULL;
	size_t at, n = 0;
	uint32_t v = 0, type = 0;

	current = "leb128";
	memcpy(p, "\xe5\x8e\x26", 3);
	CHECK(vcodec_leb128(p, 3, &v) == 3 && v == 624485 && vcodec_leb128(p, 2, &v) == 0);
	memcpy(p, "\xff\xff\xff\xff\x0f", 5);
	CHECK(vcodec_leb128(p, 5, &v) == 5 && v == 0xffffffffu);
	p[4] = 0x1f;
	CHECK(vcodec_leb128(p, 5, &v) == 0);
	memcpy(p, "\x81\x80\x80\x80\x80\x80\x80\x00\x00", 9);
	CHECK(vcodec_leb128(p, 9, &v) == 8 && v == 1);
	p[7] = 0x80;
	CHECK(vcodec_leb128(p, 9, &v) == 0);

	current = "OBUs";
	/* an extension byte; a size past the end; no size; the forbidden bit */
	memcpy(p, "\x16\xaa\x02\x01\x02\x0a\x01\x07", 8);
	at = 0;
	CHECK(vcodec_av1_obu(p, 8, &at, &type, &payload, &n) && type == 2 && n == 2 && payload == p + 3 && at == 5);
	CHECK(vcodec_av1_obu(p, 8, &at, &type, &payload, &n) && type == 1 && n == 1 && payload[0] == 7 && at == 8);
	CHECK(!vcodec_av1_obu(p, 8, &at, &type, &payload, &n) && at == 8);
	at = 5;
	CHECK(!vcodec_av1_obu(p, 7, &at, &type, &payload, &n) && at == 5);
	p[5] = 0x08;
	CHECK(!vcodec_av1_obu(p, 8, &at, &type, &payload, &n));
	p[5] = 0x8a;
	CHECK(!vcodec_av1_obu(p, 8, &at, &type, &payload, &n));

	current = "bits";
	struct vcodec_bits b = { .p = p, .bits = 24 };

	CHECK(vcodec_u(&b, 0) == 0 && vcodec_u(&b, 33) == 0 && b.over && vcodec_u(&b, 1) == 0);
	b = (struct vcodec_bits){ .p = p, .bits = 64 };
	CHECK(vcodec_u(&b, 33) == 0 && b.over && b.at == 64);   /* more than a value holds, though it is there */
	b = (struct vcodec_bits){ .p = p, .bits = 24 };
	CHECK(vcodec_u(&b, 24) == 0x16aa02 && !b.over && vcodec_u(&b, 1) == 0 && b.over);
}

/* ---- the chain ---- */

static void
chain(void)
{
	/* the parameter sets of the real streams: where each NAL unit starts, start code and all */
	enum { H_SPS = 0, H_PPS = 31, V_VPS = 0, V_SPS = 28, V_PPS = 76 };
	uint8_t p[128];
	struct vcodec_sets s;

	current = "parameter sets";
	CHECK(vcodec_sets(VCODEC_H264, h264_8, sizeof(h264_8), &s) == NULL && s.sps == 1 && s.pps_count == 1 && s.want_sps == 1);
	CHECK(vcodec_sets(VCODEC_H264, h264_8, sizeof(h264_8), NULL) == NULL);
	CHECK(vcodec_sets(VCODEC_HEVC, hevc_8, sizeof(hevc_8), &s) == NULL && s.vps == 1 && s.sps == 1 && s.want_vps == 1 && s.want_sps == 1);
	CHECK(s.pps_count == 1);
	CHECK(vcodec_sets(VCODEC_HEVC, hevc_10, sizeof(hevc_10), NULL) == NULL);
#define SAYS(codec, at, n, text) do { const char *t = vcodec_sets(codec, at, n, NULL); CHECK(t != NULL && strstr(t, text) != NULL); } while (0)
	SAYS(VCODEC_AV1, av1_8, sizeof(av1_8), "has no parameter sets");
	SAYS(VCODEC_H264, h264_8, H_PPS, "no picture");
	SAYS(VCODEC_H264, h264_8 + H_PPS, sizeof(h264_8) - H_PPS, "no sequence");
	SAYS(VCODEC_HEVC, hevc_8, V_PPS, "no picture");
	SAYS(VCODEC_HEVC, hevc_8 + V_SPS, sizeof(hevc_8) - V_SPS, "video parameter set that is not there");
	/* another picture parameter set that names a set nobody sent: pps 0, sps 1 is 1 010, then what follows */
	memcpy(p, h264_8, sizeof(h264_8));
	memcpy(p + sizeof(h264_8), "\x00\x00\x01\x68\xab\xff", 6);
	SAYS(VCODEC_H264, p, sizeof(h264_8) + 6, "sequence parameter set that is not there");
	memcpy(p, hevc_8, sizeof(hevc_8));
	memcpy(p + sizeof(hevc_8), "\x00\x00\x01\x44\x01\xab\xff", 7);
	SAYS(VCODEC_HEVC, p, sizeof(hevc_8) + 7, "sequence parameter set that is not there");
	/* ids past the last there can be: ue(32) is 11 zeros' worth 000001 00001 */
	memcpy(p, h264_8, sizeof(h264_8));
	memcpy(p + sizeof(h264_8), "\x00\x00\x01\x68\x82\x1f\xff", 7);
	SAYS(VCODEC_H264, p, sizeof(h264_8) + 7, "cannot be read");
	memcpy(p, hevc_8, sizeof(hevc_8));
	memcpy(p + sizeof(hevc_8), "\x00\x00\x01\x44\x01\x84\x7f\xff", 8);      /* sps 16: 000010001 */
	SAYS(VCODEC_HEVC, p, sizeof(hevc_8) + 8, "cannot be read");
	/* seven sub-layers and more */
	memcpy(p, hevc_8, sizeof(hevc_8));
	p[V_SPS + 6] |= 0x0e;
	SAYS(VCODEC_HEVC, p, sizeof(hevc_8), "cannot be read");
	/* another sequence parameter set's number, H.264: 0xac is 1 010..., 011 is 2 */
	memcpy(p, h264_8, sizeof(h264_8));
	p[8] = 0x6c;
	CHECK(vcodec_sets(VCODEC_H264, p, sizeof(h264_8), &s) != NULL && s.sps == 4);
	/* nothing but NAL units too short to be one */
	SAYS(VCODEC_H264, (const uint8_t *)"\0\0\1\x67\0\0\1\x68", 8, "no sequence");
#undef SAYS
}

/* ---- damage ---- */

static void
damage(void)
{
	current = "cut and turned";
	for (size_t i = 0; i < sizeof(real) / sizeof(real[0]); i++) {
		struct vcodec_info v;
		uint8_t p[128];

		for (size_t n = 0; n <= real[i].n; n++) {
			(void)parse(real[i].codec, real[i].p, n, &v);
			memcpy(p, real[i].p, n);
			if (real[i].codec < VCODEC_VP9) {
				uint8_t *copy = malloc(n != 0 ? n : 1);

				memcpy(copy, p, n);
				(void)vcodec_sets(real[i].codec, copy, n, NULL);
				free(copy);
			}
		}
		for (size_t bit = 0; bit < real[i].n * 8; bit++) {
			memcpy(p, real[i].p, real[i].n);
			p[bit / 8] ^= (uint8_t)(0x80 >> (bit & 7));
			if (parse(real[i].codec, p, real[i].n, &v) == 0) {
				CHECK(v.width >= 1 && v.width <= 65536 && v.height >= 1 && v.height <= 65536 && v.depth >= 8 && v.depth <= 14);
				CHECK(v.chroma <= 3 && v.shown_width <= v.width && v.shown_height <= v.height);
			}
			(void)vcodec_sets(real[i].codec, p, real[i].n, NULL);
		}
	}
	for (uint32_t i = 0; i < 20000; i++) {
		struct vcodec_info v;
		uint8_t p[64];
		uint32_t n = rnd(64);

		for (uint32_t k = 0; k < n; k++) {
			p[k] = (uint8_t)rnd(256);
		}
		(void)parse(VCODEC_AV1, p, n, &v);
		(void)parse(VCODEC_AV1 + 100, p, n, &v);
		(void)parse(VCODEC_VP9, p, n, &v);
		checks += 3;
	}
}

int
main(void)
{
	streams();
	written_av1();
	written_vp9();
	parts();
	chain();
	damage();
	printf("vcodec-stream: %lu checks, %lu failed\n", checks, failed);
	return failed != 0;
}
