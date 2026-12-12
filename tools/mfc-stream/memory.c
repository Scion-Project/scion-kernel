// SPDX-License-Identifier: MIT-0
/*
 * tools/mfc-stream/memory.c: part 4 of tools/mfc_stream_test.c: the memory a session needs, and the verdict (take the stream, or
 * leave it to software, and why).
 */
#include "mfc-stream/test.h"
#include "mfc-stream/recorded.h"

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

void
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

