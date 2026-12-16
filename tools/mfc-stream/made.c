// SPDX-License-Identifier: MIT-0
/*
 * tools/mfc-stream/made.c: part 2 of tools/mfc_stream_test.c: parameter sets written here bit by bit, in the shapes an encoder
 * seldom writes, each read back as written.
 */
#include "mfc-stream/test.h"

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

void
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

void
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

