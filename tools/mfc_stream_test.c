// SPDX-License-Identifier: MIT-0
/*
 * tools/mfc_stream_test.c: the Exynos video codec block's stream reader (drivers/media/mfc/hakios.mfc_stream.h) and its
 * firmware rules (hakios.mfc_fw.h) on a computer, with no phone and no firmware: what the iOS 27 fork's
 * bsd/dev/starlte_mfc.c decides before it touches the hardware. Built and run by tools/mfc-stream-test.sh under the
 * address and undefined-behaviour sanitizers; the same script then breaks the headers on purpose, one rule at a time,
 * and requires this program to fail each time.
 *
 *   1. recorded parameter sets (tools/mfc-stream/recorded.h: ffmpeg's test pattern through x264 and x265, with what
 *      ffmpeg's own readers find in them) and the 16.5 line's self-test stream: every field read as recorded;
 *   2. parameter sets written here bit by bit, in the shapes an encoder seldom writes (scaling lists, the three picture
 *      order types, a VUI with every optional part, fields, HEVC sub-layers with their own profile and level): each read
 *      back as written;
 *   3. hostile bytes: every prefix of every recorded header, and a few hundred thousand headers with bytes changed at
 *      random, each in a block of exactly its size so that a read past its end is caught: an answer or an error, never
 *      a read out of bounds, and an answer always inside the limits the driver's arithmetic relies on;
 *   4. the memory a session needs and the verdict (take it, or leave it to software, and why);
 *   5. the firmware file's checks, the version register's decoding, the block's memory layout;
 *   6. with an argument (an ext4 image the script made with mke2fs): the firmware file read out of it through the
 *      read-only reader the kernel uses on the phone's VENDOR partition.
 *
 * usage: mfc_stream_test [IMAGE EXPECTED_FILE | IMAGE --errno N | IMAGE --fault NAME]
 */
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hakios.ext4ro.h"
#include "hakios.mfc_stream.h"
#include "hakios.mfc_fw.h"
#include "mfc-stream/recorded.h"

static const uint8_t selftest_stream[] = {
#include "hakios.exynos_mfc_test.h"
};

static int failures, checks;

#define CHECK(what, ...) do {                                                   \
	checks++;                                                               \
	if (!(what)) {                                                          \
		failures++;                                                     \
		printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #what);          \
		printf(__VA_ARGS__);                                            \
		printf("\n");                                                   \
	}                                                                       \
} while (0)

/* ---- a bit writer, so that the parameter sets of part 2 are written by other code than reads them ---- */

struct w {
	uint8_t bits[4096];             /* one bit a byte: simple, and plainly right */
	size_t n;
};

static void
w_u(struct w *w, uint32_t n, uint32_t v)
{
	for (uint32_t i = n; i-- > 0;) {
		if (w->n >= sizeof(w->bits)) {
			abort();
		}
		w->bits[w->n++] = (v >> i) & 1;
	}
}

static void
w_ue(struct w *w, uint32_t v)
{
	uint64_t code = (uint64_t)v + 1;
	uint32_t len = 0;

	while ((code >> (len + 1)) != 0) {
		len++;
	}
	w_u(w, len, 0);
	w_u(w, 1, 1);
	for (uint32_t i = len; i-- > 0;) {
		w_u(w, 1, (uint32_t)(code >> i) & 1);
	}
}

static void
w_se(struct w *w, int32_t v)
{
	w_ue(w, v > 0 ? (uint32_t)(2 * v - 1) : (uint32_t)(-2 * (int64_t)v));
}

/* the NAL unit: header bytes, the payload with its stop bit and alignment, emulation prevention bytes put in; its length */
static size_t
w_nal(struct w *w, const uint8_t *header, size_t header_bytes, uint8_t *out, size_t cap, uint32_t *prevented)
{
	size_t n = 0, bytes;
	uint32_t zeros = 0;

	w_u(w, 1, 1);
	while (w->n % 8 != 0) {
		w_u(w, 1, 0);
	}
	bytes = w->n / 8;
	memcpy(out, header, header_bytes);
	n = header_bytes;
	for (size_t i = 0; i < bytes; i++) {
		uint8_t b = 0;

		for (int k = 0; k < 8; k++) {
			b = (uint8_t)((b << 1) | w->bits[8 * i + k]);
		}
		if (zeros >= 2 && b <= 3) {
			out[n++] = 3;
			zeros = 0;
			(*prevented)++;
		}
		out[n++] = b;
		zeros = b == 0 ? zeros + 1 : 0;
		if (n + 2 > cap) {
			abort();
		}
	}
	return n;
}

static uint64_t rng_state = 0x9e3779b97f4a7c15ull;

static uint32_t
rnd(uint32_t below)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 7;
	rng_state ^= rng_state << 17;
	return below == 0 ? 0 : (uint32_t)((rng_state >> 11) % below);
}

/* a copy in a block of exactly `bytes`, so that the sanitizer sees a read at buf[bytes] */
static uint8_t *
exact(const uint8_t *p, size_t bytes)
{
	uint8_t *copy = malloc(bytes == 0 ? 1 : bytes);

	if (copy == NULL) {
		abort();
	}
	if (bytes != 0) {
		memcpy(copy, p, bytes);
	}
	return copy;
}

/* ---- 1. recorded ---- */

static void
test_recorded(void)
{
	uint32_t h264 = 0, hevc = 0;

	for (size_t i = 0; i < sizeof(recorded) / sizeof(recorded[0]); i++) {
		const struct recorded *r = &recorded[i];
		struct mfc_stream_info s;
		uint8_t *copy = exact(r->header, r->bytes);
		uint32_t held = r->held < r->refs ? r->refs : r->held;
		int e;

		memset(&s, 0xa5, sizeof(s));
		e = mfc_stream_probe(r->codec, copy, r->bytes, &s);
		CHECK(e == 0, "%s: errno %d", r->name, e);
		if (e == 0) {
			CHECK(s.codec == r->codec, "%s", r->name);
			CHECK(s.width == r->width && s.height == r->height, "%s: coded %ux%u, recorded %ux%u", r->name, s.width, s.height,
			    r->width, r->height);
			CHECK(s.shown_width == r->shown_width && s.shown_height == r->shown_height, "%s: shown %ux%u, recorded %ux%u", r->name,
			    s.shown_width, s.shown_height, r->shown_width, r->shown_height);
			CHECK(s.crop_left == 0 && s.crop_top == 0, "%s: crop origin %u,%u", r->name, s.crop_left, s.crop_top);
			CHECK(s.depth_luma == r->depth && s.depth_chroma == r->depth, "%s: depth %u/%u, recorded %u", r->name, s.depth_luma,
			    s.depth_chroma, r->depth);
			CHECK(s.chroma == r->chroma, "%s: chroma %u, recorded %u", r->name, s.chroma, r->chroma);
			CHECK(s.interlaced == r->fields, "%s: fields %u, recorded %u", r->name, s.interlaced, r->fields);
			CHECK(s.level == r->level, "%s: level %u, recorded %u", r->name, s.level, r->level);
			CHECK(s.dpb == held, "%s: holds %u frames, recorded %u", r->name, s.dpb, held);
		}
		/* the other codec's reader finds no parameter set of its own in it */
		e = mfc_stream_probe(r->codec == MFC_STREAM_H264 ? MFC_STREAM_HEVC : MFC_STREAM_H264, copy, r->bytes, &s);
		CHECK(e != 0, "%s read as the other codec", r->name);
		free(copy);
		h264 += r->codec == MFC_STREAM_H264;
		hevc += r->codec == MFC_STREAM_HEVC;
	}
	CHECK(h264 >= 8 && hevc >= 6, "only %u H.264 and %u HEVC recorded streams", h264, hevc);

	/* the 16.5 line's self-test stream (6 frames, 176x144 baseline): its header is found among slice data and an SEI */
	{
		struct mfc_stream_info s;
		uint8_t *copy = exact(selftest_stream, sizeof(selftest_stream));
		int e = mfc_stream_probe(MFC_STREAM_H264, copy, sizeof(selftest_stream), &s);

		CHECK(e == 0, "the self-test stream: errno %d", e);
		CHECK(s.width == 176 && s.height == 144 && s.shown_width == 176 && s.shown_height == 144, "%ux%u", s.width, s.height);
		CHECK(s.profile == 66 && s.level == 12 && s.depth_luma == 8 && s.chroma == 1 && !s.interlaced, "profile %u level %u",
		    s.profile, s.level);
		CHECK(s.dpb == 1, "holds %u", s.dpb);     /* its VUI: max_dec_frame_buffering 1, one reference */
		CHECK(mfc_stream_verdict(&s, 8u << 20, 1u << 20, 1u << 20) == MFC_TAKE, "the self-test stream is not taken");
		free(copy);
	}
}

/* ---- 2. written here ---- */

struct h264_made {
	uint32_t profile, level, chroma, depth_luma, depth_chroma, matrix, poc, refs, mbs_wide, map_high, frame_only;
	uint32_t crop, crop_l, crop_r, crop_t, crop_b;
	uint32_t vui, sar, hrd_nal, hrd_vcl, timing, restricted, held;
};

static size_t
make_h264(const struct h264_made *m, uint8_t *out, size_t cap, uint32_t *prevented)
{
	static const uint8_t header[] = { 0x67 };
	struct w w = { .n = 0 };
	bool high = m->profile == 100 || m->profile == 110 || m->profile == 122 || m->profile == 244;

	w_u(&w, 8, m->profile);
	w_u(&w, 8, rnd(64) << 2);
	w_u(&w, 8, m->level);
	w_ue(&w, rnd(32));
	if (high) {
		w_ue(&w, m->chroma);
		if (m->chroma == 3) {
			w_u(&w, 1, 0);
		}
		w_ue(&w, m->depth_luma - 8);
		w_ue(&w, m->depth_chroma - 8);
		w_u(&w, 1, 0);
		w_u(&w, 1, m->matrix);
		if (m->matrix) {
			for (uint32_t i = 0; i < (m->chroma != 3 ? 8u : 12u); i++) {
				uint32_t present = rnd(2), size = i < 6 ? 16 : 64;
				int32_t last = 8, next = 8;

				w_u(&w, 1, present);
				for (uint32_t k = 0; present && k < size; k++) {
					if (next != 0) {
						int32_t delta = (int32_t)rnd(256) - 128;

						if (rnd(8) == 0) {
							delta = -last;  /* next 0: the list ends here in the stream */
							delta = delta < -128 ? delta + 256 : delta;
						}
						w_se(&w, delta);
						next = (last + delta + 256) % 256;
					}
					last = next == 0 ? last : next;
				}
			}
		}
	}
	w_ue(&w, rnd(13));
	w_ue(&w, m->poc);
	if (m->poc == 0) {
		w_ue(&w, rnd(13));
	} else if (m->poc == 1) {
		uint32_t cycle = rnd(6);

		w_u(&w, 1, rnd(2));
		w_se(&w, (int32_t)rnd(2000) - 1000);
		w_se(&w, (int32_t)rnd(2000) - 1000);
		w_ue(&w, cycle);
		for (uint32_t i = 0; i < cycle; i++) {
			w_se(&w, (int32_t)rnd(2000) - 1000);
		}
	}
	w_ue(&w, m->refs);
	w_u(&w, 1, rnd(2));
	w_ue(&w, m->mbs_wide - 1);
	w_ue(&w, m->map_high - 1);
	w_u(&w, 1, m->frame_only);
	if (!m->frame_only) {
		w_u(&w, 1, rnd(2));
	}
	w_u(&w, 1, 1);
	w_u(&w, 1, m->crop);
	if (m->crop) {
		w_ue(&w, m->crop_l);
		w_ue(&w, m->crop_r);
		w_ue(&w, m->crop_t);
		w_ue(&w, m->crop_b);
	}
	w_u(&w, 1, m->vui);
	if (m->vui) {
		w_u(&w, 1, m->sar != 0);
		if (m->sar) {
			w_u(&w, 8, m->sar == 2 ? 255 : 1 + rnd(16));
			if (m->sar == 2) {
				w_u(&w, 16, rnd(65536));
				w_u(&w, 16, rnd(65536));
			}
		}
		w_u(&w, 1, 1);
		w_u(&w, 1, rnd(2));
		w_u(&w, 1, 1);
		w_u(&w, 3, 5);
		w_u(&w, 1, rnd(2));
		w_u(&w, 1, 1);
		w_u(&w, 8, 1);
		w_u(&w, 8, 1);
		w_u(&w, 8, 1);
		w_u(&w, 1, 1);
		w_ue(&w, rnd(6));
		w_ue(&w, rnd(6));
		w_u(&w, 1, m->timing != 0);
		if (m->timing) {
			w_u(&w, 32, m->timing == 2 ? 1 : 1001);     /* 2: three zero bytes in a row, twice */
			w_u(&w, 32, m->timing == 2 ? 0x01000000 : 60000);
			w_u(&w, 1, 1);
		}
		for (int kind = 0; kind < 2; kind++) {
			uint32_t present = kind == 0 ? m->hrd_nal : m->hrd_vcl;

			w_u(&w, 1, present);
			if (present) {
				uint32_t count = 1 + rnd(4);

				w_ue(&w, count - 1);
				w_u(&w, 8, rnd(256));
				for (uint32_t i = 0; i < count; i++) {
					w_ue(&w, rnd(2) ? 0xfffffffeu : rnd(1u << 20));   /* the largest ue(v) there is */
					w_ue(&w, rnd(1u << 20));
					w_u(&w, 1, rnd(2));
				}
				w_u(&w, 20, rnd(1u << 20));
			}
		}
		if (m->hrd_nal || m->hrd_vcl) {
			w_u(&w, 1, rnd(2));
		}
		w_u(&w, 1, rnd(2));
		w_u(&w, 1, m->restricted);
		if (m->restricted) {
			w_u(&w, 1, 1);
			w_ue(&w, rnd(17));
			w_ue(&w, rnd(17));
			w_ue(&w, rnd(17));
			w_ue(&w, rnd(17));
			w_ue(&w, rnd(m->held + 1));
			w_ue(&w, m->held);
		}
	}
	return w_nal(&w, header, sizeof(header), out, cap, prevented);
}

/* Table A-1, written out a second time on purpose: level_idc and MaxDpbMbs */
static uint32_t
level_dpb_mbs(uint32_t level)
{
	switch (level) {
	case 10: return 396;
	case 11: return 900;
	case 12: case 13: case 20: return 2376;
	case 21: return 4752;
	case 22: case 30: return 8100;
	case 31: return 18000;
	case 32: return 20480;
	case 40: case 41: return 32768;
	case 42: return 34816;
	case 50: return 110400;
	case 51: case 52: return 184320;
	default: return 696320;
	}
}

static void
test_made_h264(void)
{
	static const uint32_t profiles[] = { 66, 77, 88, 100, 110, 122, 244 };
	static const uint32_t levels[] = { 10, 11, 12, 13, 20, 21, 22, 30, 31, 32, 40, 41, 42, 50, 51, 52, 60, 61, 62 };
	uint32_t prevented = 0, stated = 0, by_level = 0;

	for (int round = 0; round < 20000; round++) {
		struct h264_made m = { 0 };
		struct mfc_stream_info s;
		uint8_t nal[1200], *copy;
		uint32_t unit_x, unit_y, width, height, want;
		size_t bytes;
		int e;

		m.profile = profiles[rnd(7)];
		m.level = levels[rnd(19)];
		m.chroma = m.profile >= 100 ? rnd(4) : 1;
		m.depth_luma = m.profile >= 100 ? 8 + rnd(7) : 8;
		m.depth_chroma = m.profile >= 100 ? 8 + rnd(7) : 8;
		m.matrix = m.profile >= 100 ? rnd(2) : 0;
		m.poc = rnd(3);
		m.refs = rnd(17);
		m.mbs_wide = 1 + rnd(rnd(4) ? 256 : 4096);
		m.map_high = 1 + rnd(rnd(4) ? 256 : 4096);
		m.frame_only = rnd(4) != 0;
		unit_x = (m.chroma == 1 || m.chroma == 2) ? 2 : 1;
		unit_y = (m.chroma == 1 ? 2 : 1) * (2 - m.frame_only);
		width = m.mbs_wide * 16;
		height = m.map_high * 16 * (2 - m.frame_only);
		m.crop = rnd(2);
		if (m.crop) {
			m.crop_l = rnd(8);
			m.crop_r = rnd(8 / unit_x);     /* less than a macroblock in all, so there is always a picture left */
			m.crop_t = rnd(4);
			m.crop_b = rnd(8 / unit_y);
			if ((m.crop_l + m.crop_r) * unit_x >= width) {
				m.crop_l = m.crop_r = 0;
			}
			if ((m.crop_t + m.crop_b) * unit_y >= height) {
				m.crop_t = m.crop_b = 0;
			}
		}
		m.vui = rnd(4) != 0;
		m.sar = rnd(3);
		m.hrd_nal = rnd(2);
		m.hrd_vcl = rnd(2);
		m.timing = rnd(3);
		m.restricted = rnd(2);
		m.held = rnd(17);
		bytes = make_h264(&m, nal, sizeof(nal), &prevented);
		copy = exact(nal, bytes);
		e = mfc_h264_sps(copy, bytes, &s);
		CHECK(e == 0, "made H.264 %d: errno %d", round, e);
		if (e != 0) {
			free(copy);
			continue;
		}
		if (m.vui && m.restricted) {
			want = m.held;
			stated++;
		} else {
			want = level_dpb_mbs(m.level) / (m.mbs_wide * m.map_high * (2 - m.frame_only));
			want = want > 16 ? 16 : want;
			by_level++;
		}
		want = want < m.refs ? m.refs : want;
		want = want == 0 ? 1 : want;
		CHECK(s.profile == m.profile && s.level == m.level, "made H.264 %d: profile %u level %u", round, s.profile, s.level);
		CHECK(s.width == width && s.height == height, "made H.264 %d: %ux%u for %ux%u", round, s.width, s.height, width, height);
		CHECK(s.shown_width == width - (m.crop_l + m.crop_r) * unit_x && s.shown_height == height - (m.crop_t + m.crop_b) * unit_y &&
		    s.crop_left == m.crop_l * unit_x && s.crop_top == m.crop_t * unit_y, "made H.264 %d: shown %ux%u at %u,%u", round,
		    s.shown_width, s.shown_height, s.crop_left, s.crop_top);
		CHECK(s.chroma == m.chroma && s.depth_luma == m.depth_luma && s.depth_chroma == m.depth_chroma, "made H.264 %d: format", round);
		CHECK(s.interlaced == !m.frame_only, "made H.264 %d: fields", round);
		CHECK(s.dpb == want, "made H.264 %d: holds %u, should %u (level %u, %ux%u, refs %u)", round, s.dpb, want, m.level, m.mbs_wide,
		    m.map_high, m.refs);
		free(copy);
	}
	CHECK(prevented > 100, "only %u emulation prevention bytes met: the reader's removal of them is not tested", prevented);
	CHECK(stated > 1000 && by_level > 1000, "%u stated, %u by level", stated, by_level);

	/* by hand: 1920x1088 at level 4.0 with no VUI holds 32768 / (120 * 68) = 4 frames; at level 5.1, 16 (the cap) */
	{
		struct h264_made m = { .profile = 100, .level = 40, .chroma = 1, .depth_luma = 8, .depth_chroma = 8, .refs = 1,
			               .mbs_wide = 120, .map_high = 68, .frame_only = 1, .crop = 1, .crop_b = 4 };
		struct mfc_stream_info s;
		uint8_t nal[256];
		uint32_t none = 0;
		size_t bytes = make_h264(&m, nal, sizeof(nal), &none);

		CHECK(mfc_h264_sps(nal, bytes, &s) == 0 && s.dpb == 4 && s.shown_height == 1080, "1080p level 4.0: holds %u, shows %u", s.dpb,
		    s.shown_height);
		m.level = 51;
		bytes = make_h264(&m, nal, sizeof(nal), &none);
		CHECK(mfc_h264_sps(nal, bytes, &s) == 0 && s.dpb == 16, "1080p level 5.1: holds %u", s.dpb);
		m.level = 30;           /* 8100 / 8160 = 0: one frame all the same, and never fewer than the references */
		bytes = make_h264(&m, nal, sizeof(nal), &none);
		CHECK(mfc_h264_sps(nal, bytes, &s) == 0 && s.dpb == 1, "1080p level 3.0: holds %u", s.dpb);
		m.refs = 6;
		bytes = make_h264(&m, nal, sizeof(nal), &none);
		CHECK(mfc_h264_sps(nal, bytes, &s) == 0 && s.dpb == 6, "1080p level 3.0, 6 references: holds %u", s.dpb);
		/* what is refused: a crop that leaves nothing, a value past its range, not a parameter set at all */
		m.crop_b = 544;
		bytes = make_h264(&m, nal, sizeof(nal), &none);
		CHECK(mfc_h264_sps(nal, bytes, &s) == MFC_STREAM_EINVAL, "a crop of the whole picture was taken");
		m.crop_b = 4;
		m.refs = 17;
		bytes = make_h264(&m, nal, sizeof(nal), &none);
		CHECK(mfc_h264_sps(nal, bytes, &s) == MFC_STREAM_EINVAL, "17 reference frames were taken");
		m.refs = 1;
		m.chroma = 4;
		bytes = make_h264(&m, nal, sizeof(nal), &none);
		CHECK(mfc_h264_sps(nal, bytes, &s) == MFC_STREAM_EINVAL, "chroma_format_idc 4 was taken");
		m.chroma = 1;
		m.depth_luma = 15;
		bytes = make_h264(&m, nal, sizeof(nal), &none);
		CHECK(mfc_h264_sps(nal, bytes, &s) == MFC_STREAM_EINVAL, "15 bits a sample was taken");
		m.depth_luma = 8;
		bytes = make_h264(&m, nal, sizeof(nal), &none);
		CHECK(mfc_h264_sps(nal, bytes, &s) == 0, "the plain one again");
		nal[0] = 0x68;
		CHECK(mfc_h264_sps(nal, bytes, &s) == MFC_STREAM_EINVAL, "a picture parameter set was read as a sequence one");
		nal[0] = 0xe7;
		CHECK(mfc_h264_sps(nal, bytes, &s) == MFC_STREAM_EINVAL, "forbidden_zero_bit set was taken");
		nal[0] = 0x67;
		CHECK(mfc_h264_sps(nal, 3, &s) == MFC_STREAM_EINVAL && mfc_h264_sps(NULL, bytes, &s) == MFC_STREAM_EINVAL &&
		    mfc_h264_sps(nal, bytes, NULL) == MFC_STREAM_EINVAL, "no bytes, no pointer");
	}
}

struct hevc_made {
	uint32_t max_sub, profile, level, chroma, width, height, window, win_l, win_r, win_t, win_b, depth_luma, depth_chroma;
	uint32_t ordering, held[7];
};

static size_t
make_hevc(const struct hevc_made *m, uint8_t *out, size_t cap, uint32_t *prevented)
{
	static const uint8_t header[] = { 0x42, 0x01 };
	struct w w = { .n = 0 };
	uint32_t profile_present[8], level_present[8];

	w_u(&w, 4, rnd(16));
	w_u(&w, 3, m->max_sub);
	w_u(&w, 1, rnd(2));
	w_u(&w, 2, 0);
	w_u(&w, 1, rnd(2));
	w_u(&w, 5, m->profile);
	w_u(&w, 32, rnd(2) ? 0x60000000 : 0);
	w_u(&w, 4, rnd(16));
	w_u(&w, 32, 0);
	w_u(&w, 12, 0);
	w_u(&w, 8, m->level);
	for (uint32_t i = 0; i < m->max_sub; i++) {
		w_u(&w, 1, profile_present[i] = rnd(2));
		w_u(&w, 1, level_present[i] = rnd(2));
	}
	if (m->max_sub > 0) {
		w_u(&w, 2 * (8 - m->max_sub), 0);
	}
	for (uint32_t i = 0; i < m->max_sub; i++) {
		if (profile_present[i]) {
			w_u(&w, 8, rnd(256));
			w_u(&w, 32, rnd(2) ? 0xffffffffu : 0);
			w_u(&w, 32, 0);
			w_u(&w, 16, rnd(65536));
		}
		if (level_present[i]) {
			w_u(&w, 8, 30 * (1 + rnd(6)));
		}
	}
	w_ue(&w, rnd(16));
	w_ue(&w, m->chroma);
	if (m->chroma == 3) {
		w_u(&w, 1, 0);
	}
	w_ue(&w, m->width);
	w_ue(&w, m->height);
	w_u(&w, 1, m->window);
	if (m->window) {
		w_ue(&w, m->win_l);
		w_ue(&w, m->win_r);
		w_ue(&w, m->win_t);
		w_ue(&w, m->win_b);
	}
	w_ue(&w, m->depth_luma - 8);
	w_ue(&w, m->depth_chroma - 8);
	w_ue(&w, rnd(13));
	w_u(&w, 1, m->ordering);
	for (uint32_t i = m->ordering ? 0 : m->max_sub; i <= m->max_sub; i++) {
		w_ue(&w, m->held[i] - 1);
		w_ue(&w, rnd(m->held[i]));
		w_ue(&w, rnd(8));
	}
	/* what follows in a real one (coding block sizes and on) is not read: some bits of it */
	w_ue(&w, rnd(3));
	w_ue(&w, rnd(3));
	w_u(&w, 16, rnd(65536));
	return w_nal(&w, header, sizeof(header), out, cap, prevented);
}

static void
test_made_hevc(void)
{
	uint32_t prevented = 0, layered = 0;

	for (int round = 0; round < 20000; round++) {
		struct hevc_made m = { 0 };
		struct mfc_stream_info s;
		uint8_t nal[400], *copy;
		uint32_t unit_x, unit_y;
		size_t bytes;
		int e;

		m.max_sub = rnd(2) ? 0 : rnd(7);
		layered += m.max_sub != 0;
		m.profile = 1 + rnd(4);
		m.level = 30 * (1 + rnd(6));
		m.chroma = rnd(4);
		m.width = 8 * (1 + rnd(rnd(4) ? 512 : 8191));
		m.height = 8 * (1 + rnd(rnd(4) ? 512 : 8191));
		unit_x = (m.chroma == 1 || m.chroma == 2) ? 2 : 1;
		unit_y = m.chroma == 1 ? 2 : 1;
		m.window = rnd(2);
		if (m.window) {
			m.win_l = rnd(4 / unit_x);
			m.win_r = rnd(4 / unit_x);
			m.win_t = rnd(4 / unit_y);
			m.win_b = rnd(4 / unit_y);
		}
		m.depth_luma = 8 + rnd(9);
		m.depth_chroma = 8 + rnd(9);
		m.ordering = rnd(2);
		for (int i = 0; i < 7; i++) {
			m.held[i] = 1 + rnd(16);
		}
		bytes = make_hevc(&m, nal, sizeof(nal), &prevented);
		copy = exact(nal, bytes);
		e = mfc_hevc_sps(copy, bytes, &s);
		CHECK(e == 0, "made HEVC %d: errno %d", round, e);
		if (e == 0) {
			CHECK(s.profile == m.profile && s.level == m.level, "made HEVC %d: profile %u level %u", round, s.profile, s.level);
			CHECK(s.width == m.width && s.height == m.height, "made HEVC %d: %ux%u", round, s.width, s.height);
			CHECK(s.shown_width == m.width - (m.win_l + m.win_r) * unit_x && s.shown_height == m.height - (m.win_t + m.win_b) * unit_y &&
			    s.crop_left == m.win_l * unit_x && s.crop_top == m.win_t * unit_y, "made HEVC %d: window", round);
			CHECK(s.chroma == m.chroma && s.depth_luma == m.depth_luma && s.depth_chroma == m.depth_chroma, "made HEVC %d: format", round);
			CHECK(s.dpb == m.held[m.max_sub] && !s.interlaced, "made HEVC %d: holds %u, written %u (%u sub-layers, ordering %u)", round,
			    s.dpb, m.held[m.max_sub], m.max_sub + 1, m.ordering);
		}
		free(copy);
	}
	CHECK(prevented > 100 && layered > 1000, "%u prevention bytes, %u with sub-layers", prevented, layered);
	{
		struct hevc_made m = { .profile = 1, .level = 120, .chroma = 1, .width = 1920, .height = 1080, .depth_luma = 8,
			               .depth_chroma = 8, .held = { 5 } };
		struct mfc_stream_info s;
		uint8_t nal[128];
		uint32_t none = 0;
		size_t bytes = make_hevc(&m, nal, sizeof(nal), &none);

		CHECK(mfc_hevc_sps(nal, bytes, &s) == 0 && s.width == 1920 && s.dpb == 5, "the plain HEVC one");
		m.width = 0;
		bytes = make_hevc(&m, nal, sizeof(nal), &none);
		CHECK(mfc_hevc_sps(nal, bytes, &s) == MFC_STREAM_EINVAL, "a picture 0 wide was taken");
		m.width = 1920;
		m.window = 1;
		m.win_t = 270;
		m.win_b = 270;
		bytes = make_hevc(&m, nal, sizeof(nal), &none);
		CHECK(mfc_hevc_sps(nal, bytes, &s) == MFC_STREAM_EINVAL, "a window that leaves nothing was taken");
		m.window = 0;
		m.held[0] = 17;
		bytes = make_hevc(&m, nal, sizeof(nal), &none);
		CHECK(mfc_hevc_sps(nal, bytes, &s) == MFC_STREAM_EINVAL, "17 held pictures were taken");
		m.held[0] = 5;
		m.depth_luma = 17;
		bytes = make_hevc(&m, nal, sizeof(nal), &none);
		CHECK(mfc_hevc_sps(nal, bytes, &s) == MFC_STREAM_EINVAL, "17 bits a sample was taken");
		m.depth_luma = 8;
		bytes = make_hevc(&m, nal, sizeof(nal), &none);
		nal[0] = 0x40;          /* a video parameter set's header */
		CHECK(mfc_hevc_sps(nal, bytes, &s) == MFC_STREAM_EINVAL, "a VPS was read as an SPS");
		nal[0] = 0x42;
		CHECK(mfc_hevc_sps(nal, 5, &s) == MFC_STREAM_EINVAL, "five bytes were taken");
	}
}

/* ---- 3. hostile ---- */

static bool
info_same(const struct mfc_stream_info *a, const struct mfc_stream_info *b)
{
	return a->codec == b->codec && a->profile == b->profile && a->level == b->level && a->width == b->width && a->height == b->height &&
	       a->shown_width == b->shown_width && a->shown_height == b->shown_height && a->crop_left == b->crop_left &&
	       a->crop_top == b->crop_top && a->depth_luma == b->depth_luma && a->depth_chroma == b->depth_chroma && a->chroma == b->chroma &&
	       a->interlaced == b->interlaced && a->dpb == b->dpb;
}

/* what every answer must satisfy, whatever the bytes were: the driver's arithmetic leans on these */
static void
check_limits(const struct mfc_stream_info *s, const char *what)
{
	uint64_t stride, plane0, plane1, bytes;

	CHECK(s->width >= 8 && s->width <= 65536 && s->height >= 8 && s->height <= 131072, "%s: %ux%u", what, s->width, s->height);
	CHECK(((s->width | s->height) & (s->codec == MFC_STREAM_H264 ? 15 : 7)) == 0, "%s: %ux%u is not whole blocks", what, s->width, s->height);
	CHECK(s->shown_width >= 1 && s->shown_width <= s->width && s->shown_height >= 1 && s->shown_height <= s->height, "%s: shown %ux%u of %ux%u",
	    what, s->shown_width, s->shown_height, s->width, s->height);
	CHECK(s->crop_left < s->width && s->crop_top < s->height && s->crop_left + s->shown_width <= s->width &&
	    s->crop_top + s->shown_height <= s->height, "%s: the shown part is outside the picture", what);
	CHECK(s->depth_luma >= 8 && s->depth_luma <= 16 && s->depth_chroma >= 8 && s->depth_chroma <= 16 && s->chroma <= 3, "%s: format", what);
	CHECK(s->dpb >= 1 && s->dpb <= 16, "%s: holds %u", what, s->dpb);
	mfc_frame_planes(s->codec, s->width, s->height, &stride, &plane0, &plane1);
	bytes = mfc_session_bytes(s, 6u << 20, 4u << 20);
	CHECK(plane0 >= (uint64_t)s->width * s->height && bytes > plane0 + plane1 && bytes < (1ull << 40), "%s: sizes", what);
	(void)mfc_stream_verdict(s, 31u << 20, 6u << 20, 4u << 20);
}

static void
test_hostile(void)
{
	uint32_t answers = 0, errors = 0;

	for (size_t i = 0; i < sizeof(recorded) / sizeof(recorded[0]); i++) {
		const struct recorded *r = &recorded[i];
		struct mfc_stream_info whole, s;

		if (mfc_stream_probe(r->codec, r->header, r->bytes, &whole) != 0) {
			continue;       /* said by test_recorded */
		}
		/* every prefix: the whole answer, or an error; a cut parameter set never reads as another one */
		for (size_t cut = 0; cut < r->bytes; cut++) {
			uint8_t *copy = exact(r->header, cut);
			int e = mfc_stream_probe(r->codec, copy, cut, &s);

			CHECK(e == MFC_STREAM_EINVAL || e == MFC_STREAM_ENOENT || (e == 0 && info_same(&s, &whole)), "%s cut at %zu: %d", r->name,
			    cut, e);
			free(copy);
		}
		/* bytes changed at random */
		for (int round = 0; round < 20000; round++) {
			uint8_t *copy = exact(r->header, r->bytes);
			uint32_t changes = 1 + rnd(4);
			int e;

			for (uint32_t k = 0; k < changes; k++) {
				size_t at = 4 + rnd((uint32_t)r->bytes - 4);

				copy[at] = rnd(3) ? (uint8_t)rnd(256) : (uint8_t)(copy[at] ^ (1u << rnd(8)));
			}
			e = mfc_stream_probe(r->codec, copy, r->bytes, &s);
			CHECK(e == 0 || e == MFC_STREAM_EINVAL || e == MFC_STREAM_ENOENT, "%s changed: %d", r->name, e);
			if (e == 0) {
				check_limits(&s, r->name);
				answers++;
			} else {
				errors++;
			}
			free(copy);
		}
	}
	/* nothing but noise, and nothing but start codes */
	for (int round = 0; round < 50000; round++) {
		size_t bytes = rnd(200);
		uint8_t *copy = malloc(bytes == 0 ? 1 : bytes);
		struct mfc_stream_info s;
		uint32_t codec = rnd(2);
		int e;

		for (size_t k = 0; k < bytes; k++) {
			copy[k] = rnd(4) == 0 ? 0 : (rnd(4) == 0 ? 1 : (uint8_t)rnd(256));
		}
		if (bytes >= 6 && rnd(2)) {
			copy[0] = copy[1] = 0;
			copy[2] = 1;
			copy[3] = codec == MFC_STREAM_H264 ? 0x67 : 0x42;
			copy[4] = codec == MFC_STREAM_H264 ? 100 : 1;
		}
		e = mfc_stream_probe(codec, copy, bytes, &s);
		CHECK(e == 0 || e == MFC_STREAM_EINVAL || e == MFC_STREAM_ENOENT, "noise: %d", e);
		if (e == 0) {
			check_limits(&s, "noise");
			answers++;
		} else {
			errors++;
		}
		free(copy);
	}
	CHECK(answers > 1000 && errors > 1000, "%u answers and %u errors from hostile bytes: one of the two is hardly tested", answers, errors);
	{
		struct mfc_stream_info s;
		static const uint8_t none[] = { 0, 0, 0, 1, 0x68, 0xce, 0x06, 0x4b, 0x20 };

		CHECK(mfc_stream_probe(MFC_STREAM_H264, none, sizeof(none), &s) == MFC_STREAM_ENOENT, "a header with no parameter set");
		CHECK(mfc_stream_probe(MFC_STREAM_H264, none, 0, &s) == MFC_STREAM_ENOENT, "an empty header");
		CHECK(mfc_stream_probe(2, none, sizeof(none), &s) == MFC_STREAM_EINVAL, "a codec there is not");
		CHECK(mfc_stream_probe(MFC_STREAM_H264, NULL, 9, &s) == MFC_STREAM_EINVAL, "no header");
	}
}

/* ---- 4. memory and the verdict ---- */

static const struct recorded *
find(const char *name)
{
	for (size_t i = 0; i < sizeof(recorded) / sizeof(recorded[0]); i++) {
		if (strcmp(recorded[i].name, name) == 0) {
			return &recorded[i];
		}
	}
	printf("no recorded stream %s\n", name);
	exit(1);
}

static enum mfc_verdict
verdict_of(const char *name, uint64_t room, uint64_t cpb, uint64_t scratch, uint64_t *bytes)
{
	const struct recorded *r = find(name);
	struct mfc_stream_info s;

	if (mfc_stream_probe(r->codec, r->header, r->bytes, &s) != 0) {
		return (enum mfc_verdict)-1;
	}
	if (bytes != NULL) {
		*bytes = mfc_session_bytes(&s, cpb, scratch);
	}
	return mfc_stream_verdict(&s, room, cpb, scratch);
}

static void
test_memory(bool table)
{
	uint64_t stride, plane0, plane1, bytes, cpb = 6u << 20, scratch = 4u << 20, large = 127u << 20, small;
	struct mfc_fw_layout layout;
	struct mfc_stream_info s = { .codec = MFC_STREAM_H264, .width = 1920, .height = 1088, .depth_luma = 8, .depth_chroma = 8, .chroma = 1,
		                     .dpb = 4 };

	/* by hand, 1920x1088 H.264: rows of 1920, 1088 luma rows (a multiple of 32 already), 544 + 16 chroma rows */
	mfc_frame_planes(MFC_STREAM_H264, 1920, 1088, &stride, &plane0, &plane1);
	CHECK(stride == 1920 && plane0 == 2088960 && plane1 == 1075200, "1080p H.264 planes %llu %llu %llu", (unsigned long long)stride,
	    (unsigned long long)plane0, (unsigned long long)plane1);
	/* 854x482 H.264: 864 a row, 482 rows up to 496 and then to 512 (the 32-row rule), 248 + 16 chroma rows */
	mfc_frame_planes(MFC_STREAM_H264, 854, 482, &stride, &plane0, &plane1);
	CHECK(stride == 864 && plane0 == 864 * 512 && plane1 == 864 * 264, "482-row H.264 planes %llu %llu", (unsigned long long)plane0,
	    (unsigned long long)plane1);
	/* HEVC has no 32-row rule: 864 x 496 */
	mfc_frame_planes(MFC_STREAM_HEVC, 854, 482, &stride, &plane0, &plane1);
	CHECK(stride == 864 && plane0 == 864 * 496 && plane1 == 864 * 264, "482-row HEVC planes %llu %llu", (unsigned long long)plane0,
	    (unsigned long long)plane1);
	/* a plane that does not come to a multiple of 256: 1000 x 16 HEVC is 1008 * 16 = 16128, up to 16128 (63 * 256); 24 x 16: 512 */
	mfc_frame_planes(MFC_STREAM_HEVC, 24, 16, &stride, &plane0, &plane1);
	CHECK(stride == 32 && plane0 == 512 && plane1 == 32 * 24, "24x16 HEVC planes %llu %llu", (unsigned long long)plane0,
	    (unsigned long long)plane1);
	mfc_frame_planes(MFC_STREAM_HEVC, 40, 24, &stride, &plane0, &plane1);    /* 48 * 32 = 1536; chroma 48 * 32 = 1536 */
	CHECK(stride == 48 && plane0 == 1536 && plane1 == 1536, "40x24 HEVC planes %llu %llu", (unsigned long long)plane0,
	    (unsigned long long)plane1);
	mfc_frame_planes(MFC_STREAM_HEVC, 16, 8, &stride, &plane0, &plane1);     /* 16 * 16 = 256; chroma 16 * 24 = 384, up to 512 */
	CHECK(plane0 == 256 && plane1 == 512, "16x8 HEVC planes %llu %llu", (unsigned long long)plane0, (unsigned long long)plane1);
	/* 16x16 H.264: luma 16 * 32 = 512; chroma 16 * 24 = 384, up to 512 */
	mfc_frame_planes(MFC_STREAM_H264, 16, 16, &stride, &plane0, &plane1);
	CHECK(plane0 == 512 && plane1 == 512, "16x16 planes %llu %llu", (unsigned long long)plane0, (unsigned long long)plane1);
	CHECK(mfc_mv_bytes(MFC_STREAM_H264, 1920, 1088) == 120 * 68 * 64 + 1024, "1080p H.264 MV");
	CHECK(mfc_mv_bytes(MFC_STREAM_H264, 1920, 1080) == 120 * 68 * 64 + 1024, "1080p H.264 MV, uncropped height");
	CHECK(mfc_mv_bytes(MFC_STREAM_HEVC, 1920, 1080) == 30 * 17 * 256 + 512, "1080p HEVC MV");
	/* the session, by hand: 4 + 3 frames of 3164160 bytes (3166208 to the page), 7 MV buffers, 2 MB context, the stream, scratch */
	CHECK(mfc_session_frames(&s) == 7, "frames %u", mfc_session_frames(&s));
	bytes = mfc_session_bytes(&s, cpb, scratch);
	CHECK(bytes == (2u << 20) + cpb + 7 * 3166208ull + MFC_ROUND_UP(scratch + 7 * 523264ull, 4096), "1080p session %llu", (unsigned long long)bytes);
	s.dpb = 16;
	CHECK(mfc_session_frames(&s) == 19, "frames %u", mfc_session_frames(&s));
	s.dpb = 40;             /* no parser gives this; the cap holds all the same */
	CHECK(mfc_session_frames(&s) == MFC_SESSION_MAX_DPB, "frames %u", mfc_session_frames(&s));
	s.dpb = 4;

	/* the verdict's order and edges */
	CHECK(mfc_stream_verdict(&s, bytes, cpb, scratch) == MFC_TAKE, "a session that just fits");
	CHECK(mfc_stream_verdict(&s, bytes - 1, cpb, scratch) == MFC_LEAVE_MEMORY, "a session a byte too large");
	s.depth_chroma = 10;
	CHECK(mfc_stream_verdict(&s, large, cpb, scratch) == MFC_LEAVE_DEPTH, "10-bit chroma");
	s.depth_chroma = 8;
	s.depth_luma = 10;
	CHECK(mfc_stream_verdict(&s, large, cpb, scratch) == MFC_LEAVE_DEPTH, "10-bit luma");
	s.depth_luma = 8;
	for (uint32_t chroma = 0; chroma < 4; chroma++) {
		s.chroma = chroma;
		CHECK(mfc_stream_verdict(&s, large, cpb, scratch) == (chroma == 1 ? MFC_TAKE : MFC_LEAVE_CHROMA), "chroma %u", chroma);
	}
	s.chroma = 1;
	s.width = 4096;
	s.height = 2304;
	CHECK(mfc_stream_verdict(&s, 1ull << 32, cpb, scratch) == MFC_TAKE, "4096 wide");
	s.width = 4112;
	CHECK(mfc_stream_verdict(&s, 1ull << 32, cpb, scratch) == MFC_LEAVE_SIZE, "4112 wide");
	s.width = 1920;
	s.height = 4112;
	CHECK(mfc_stream_verdict(&s, 1ull << 32, cpb, scratch) == MFC_LEAVE_SIZE, "4112 high");
	s.height = 8;
	CHECK(mfc_stream_verdict(&s, 1ull << 32, cpb, scratch) == MFC_LEAVE_SIZE, "8 high");
	for (int v = MFC_TAKE; v <= MFC_LEAVE_MEMORY; v++) {
		CHECK(strcmp(mfc_verdict_name((enum mfc_verdict)v), "?") != 0, "verdict %d has no name", v);
	}

	/* the recorded streams, in the 16.5 line's window (128 MB less the firmware) and in the iOS 27 window of stage 1 (32 MB) */
	CHECK(mfc_fw_layout(0xCE000000u, 32u << 20, &layout), "the 32 MB window");
	small = layout.sessions_bytes;
	CHECK(verdict_of("h264_1080_high", large, cpb, scratch, NULL) == MFC_TAKE, "1080p H.264 in 127 MB");
	CHECK(verdict_of("hevc_1080_main", large, cpb, scratch, NULL) == MFC_TAKE, "1080p HEVC in 127 MB");
	CHECK(verdict_of("h264_2160_high", large, cpb, scratch, NULL) == MFC_TAKE, "4K H.264 in 127 MB");
	CHECK(verdict_of("hevc_2160_main", large, cpb, scratch, NULL) == MFC_TAKE, "4K HEVC in 127 MB");
	CHECK(verdict_of("h264_2160_high", small, cpb, scratch, NULL) == MFC_LEAVE_MEMORY, "4K H.264 in 32 MB");
	CHECK(verdict_of("hevc_2160_main", small, cpb, scratch, NULL) == MFC_LEAVE_MEMORY, "4K HEVC in 32 MB");
	CHECK(verdict_of("h264_1080_high", small, cpb, scratch, NULL) == MFC_LEAVE_MEMORY, "1080p H.264 in 32 MB with a 6 MB stream buffer");
	CHECK(verdict_of("h264_482_odd", small, cpb, scratch, NULL) == MFC_TAKE, "480p H.264 in 32 MB");
	CHECK(verdict_of("h264_144_baseline", small, cpb, scratch, NULL) == MFC_TAKE, "QCIF in 32 MB");
	CHECK(verdict_of("h264_720_high10", large, cpb, scratch, NULL) == MFC_LEAVE_DEPTH, "High 10");
	CHECK(verdict_of("hevc_1080_main10", large, cpb, scratch, NULL) == MFC_LEAVE_DEPTH, "Main 10");
	CHECK(verdict_of("h264_480_422", large, cpb, scratch, NULL) == MFC_LEAVE_CHROMA, "4:2:2");
	CHECK(verdict_of("h264_240_444", large, cpb, scratch, NULL) == MFC_LEAVE_CHROMA, "4:4:4");
	CHECK(verdict_of("hevc_240_444", large, cpb, scratch, NULL) == MFC_LEAVE_CHROMA, "HEVC 4:4:4");
	CHECK(verdict_of("hevc_480_422", large, cpb, scratch, NULL) == MFC_LEAVE_DEPTH, "HEVC 4:2:2 10-bit: depth is said first");
	CHECK(verdict_of("h264_1080_fields", large, cpb, scratch, NULL) == MFC_TAKE, "fields");
	if (table) {
		printf("a session's memory (6 MB stream buffer, 4 MB allowed for the firmware's scratch), and the verdict in 32 MB and 128 MB windows:\n");
		for (size_t i = 0; i < sizeof(recorded) / sizeof(recorded[0]); i++) {
			enum mfc_verdict in_small = verdict_of(recorded[i].name, small, cpb, scratch, &bytes);
			enum mfc_verdict in_large = verdict_of(recorded[i].name, large, cpb, scratch, &bytes);

			printf("  %-18s %5.1f MB  32 MB: %-60s 128 MB: %s\n", recorded[i].name, (double)bytes / (1 << 20), mfc_verdict_name(in_small),
			    mfc_verdict_name(in_large));
		}
	}
}

/* ---- 5. the firmware's rules ---- */

static void
fill(uint8_t *p, size_t bytes)
{
	for (size_t i = 0; i < bytes; i++) {
		p[i] = (uint8_t)rnd(256);
	}
}

static void
test_firmware(void)
{
	uint8_t *fw = malloc(MFC_FW_ROOM + 4096);
	struct mfc_fw_layout l;
	struct mfc_fw_version v;

	fill(fw, MFC_FW_ROOM + 4096);
	CHECK(mfc_fw_check(fw, 682192) == MFC_FW_OK, "a file of the size of LineageOS 24's");
	CHECK(mfc_fw_check(fw, MFC_FW_LEAST) == MFC_FW_OK && mfc_fw_check(fw, MFC_FW_LEAST - 1) == MFC_FW_SHORT, "the least size");
	CHECK(mfc_fw_check(fw, MFC_FW_ROOM) == MFC_FW_OK && mfc_fw_check(fw, MFC_FW_ROOM + 1) == MFC_FW_LONG, "the most size");
	CHECK(mfc_fw_check(fw, 0) == MFC_FW_SHORT && mfc_fw_check(NULL, 682192) == MFC_FW_SHORT, "nothing");
	{
		/* in a block of exactly the size, so that the tail's check reading past it is caught */
		uint8_t *copy = exact(fw, 682192);

		CHECK(mfc_fw_check(copy, 682192) == MFC_FW_OK, "the exact one");
		memset(copy, 0, 4096);
		CHECK(mfc_fw_check(copy, 682192) == MFC_FW_BLANK, "a head of zeros");
		copy[4095] = 1;
		CHECK(mfc_fw_check(copy, 682192) == MFC_FW_OK, "a head of zeros but one byte");
		memset(copy + 682192 - 4096, 0xff, 4096);
		CHECK(mfc_fw_check(copy, 682192) == MFC_FW_BLANK, "a tail of ff (erased flash)");
		copy[682192 - 4096] = 0;
		CHECK(mfc_fw_check(copy, 682192) == MFC_FW_OK, "a tail of ff but one byte");
		free(copy);
	}
	for (int f = MFC_FW_OK; f <= MFC_FW_BLANK; f++) {
		CHECK(strcmp(mfc_fw_fault_name((enum mfc_fw_fault)f), "?") != 0, "fault %d has no name", f);
	}
	CHECK(mfc_fw_crc32((const uint8_t *)"123456789", 9) == 0xcbf43926u, "CRC-32's check value");
	CHECK(mfc_fw_crc32(fw, 0) == 0, "CRC-32 of nothing");

	/* FW_VERSION: 'D' 18-03-28 is plausible; what a dead or absent block reads is not */
	v = mfc_fw_version(0x44180328u);
	CHECK(v.plausible && v.year == 18 && v.month == 3 && v.day == 28 && v.kind == 'D', "%u-%u-%u %c", v.year, v.month, v.day, v.kind);
	v = mfc_fw_version(0x00191231u);
	CHECK(v.plausible && v.year == 19 && v.month == 12 && v.day == 31 && v.kind == '?', "a date with no kind");
	CHECK(!mfc_fw_version(0).plausible && !mfc_fw_version(0xffffffffu).plausible, "all zeros, all ones");
	CHECK(!mfc_fw_version(0x44181328u).plausible, "month 13");
	CHECK(!mfc_fw_version(0x44180332u).plausible, "day 32");
	CHECK(!mfc_fw_version(0x44180300u).plausible, "day 0");
	CHECK(!mfc_fw_version(0x441a0328u).plausible, "a year that is not decimal");
	CHECK(!mfc_fw_version(0x4418031au).plausible, "a day that is not decimal");

	/* the window: stage 1's 32 MB under the panel's carve-out, and what is refused */
	CHECK(mfc_fw_layout(0xCE000000u, 32u << 20, &l) && l.image == 0xCE000000u && l.context == 0xCE100000u && l.sessions == 0xCE108000u &&
	    l.sessions_bytes == (32u << 20) - 0x108000u, "the 32 MB window: %#x %#x %#x %#x", l.image, l.context, l.sessions, l.sessions_bytes);
	CHECK(l.sessions + (uint64_t)l.sessions_bytes == 0xD0000000ull, "the window's end");
	CHECK(mfc_fw_layout(0xCE000000u, 0x108000, &l) && l.sessions_bytes == 0, "a window of the firmware alone");
	CHECK(!mfc_fw_layout(0xCE000000u, 0x107000, &l), "a window a page too small");
	CHECK(!mfc_fw_layout(0xCE000800u, 32u << 20, &l) && !mfc_fw_layout(0xCE000000u, (32u << 20) + 1, &l), "not page aligned");
	CHECK(mfc_fw_layout(0xFFE00000u, 0x200000, &l) && l.sessions + (uint64_t)l.sessions_bytes == 0x100000000ull, "up to 4 GB exactly");
	CHECK(!mfc_fw_layout(0xFFE00000u, 0x201000, &l), "past 4 GB");
	CHECK(!mfc_fw_layout(0x100000000ull, 32u << 20, &l) && !mfc_fw_layout(0x8C0000000ull, 32u << 20, &l), "above 4 GB");
	CHECK(!mfc_fw_layout(0, ~0ull & ~0xfffull, &l), "a size that wraps");
	free(fw);
}

/* ---- 6. the firmware file out of an ext4 image ---- */

struct image {
	int fd;
	uint64_t reads, bytes;
};

static int
image_read(void *ctx, uint64_t off, void *dst, uint32_t len)
{
	struct image *im = ctx;
	ssize_t n = pread(im->fd, dst, len, (off_t)off);

	im->reads++;
	im->bytes += len;
	return n == (ssize_t)len ? 0 : EIO;
}

static const char *fault_words[] = { "ok", "short", "long", "blank" };

static int
test_image(int argc, char **argv)
{
	struct image im = { .fd = open(argv[1], O_RDONLY) };       /* read only: there is no other way in */
	uint8_t *blk = malloc(65536), *blk2 = malloc(65536), *dst = malloc(MFC_FW_ROOM);
	enum mfc_fw_fault fault = MFC_FW_OK;
	uint64_t size = 0;
	int e;

	if (im.fd < 0 || argc < 3) {
		printf("usage: mfc_stream_test IMAGE EXPECTED_FILE | IMAGE --errno N | IMAGE --fault NAME\n");
		return 2;
	}
	e = mfc_fw_from_partition(image_read, &im, blk, blk2, 65536, dst, &size, &fault);
	if (strcmp(argv[2], "--errno") == 0 && argc > 3) {
		CHECK(e == atoi(argv[3]), "%s: errno %d, expected %s", argv[1], e, argv[3]);
		CHECK(e == 0 || size == 0 || e == ENOSPC, "%s: an error with a size", argv[1]);
	} else if (strcmp(argv[2], "--fault") == 0 && argc > 3) {
		CHECK(e == 0, "%s: errno %d", argv[1], e);
		CHECK(e == 0 && strcmp(fault_words[fault], argv[3]) == 0, "%s: %s, expected %s", argv[1], fault_words[fault], argv[3]);
	} else {
		FILE *f = fopen(argv[2], "rb");
		uint8_t *want = malloc(MFC_FW_ROOM + 1);
		size_t n = f != NULL ? fread(want, 1, MFC_FW_ROOM + 1, f) : 0;

		CHECK(e == 0 && fault == MFC_FW_OK, "%s: errno %d, %s", argv[1], e, mfc_fw_fault_name(fault));
		CHECK(size == n && n != 0 && memcmp(dst, want, n) == 0, "%s: %llu bytes read, the file has %zu, or they differ", argv[1],
		    (unsigned long long)size, n);
		CHECK(mfc_fw_crc32(dst, size) == mfc_fw_crc32(want, n), "CRC-32");
		if (f != NULL) {
			fclose(f);
		}
		free(want);
		printf("%s: %s read through the ext4 reader: %llu bytes, CRC-32 %08x, %llu reads of %llu bytes in all\n", argv[1], MFC_FW_PATH,
		    (unsigned long long)size, mfc_fw_crc32(dst, size), (unsigned long long)im.reads, (unsigned long long)im.bytes);
	}
	close(im.fd);
	free(blk);
	free(blk2);
	free(dst);
	return failures != 0;
}

int
main(int argc, char **argv)
{
	if (argc > 1 && strcmp(argv[1], "--table") != 0) {
		return test_image(argc, argv);
	}
	test_recorded();
	test_made_h264();
	test_made_hevc();
	test_hostile();
	test_memory(argc > 1);
	test_firmware();
	printf("mfc_stream_test: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
