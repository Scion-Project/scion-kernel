// SPDX-License-Identifier: MIT-0
/*
 * tools/mfc_encode_test.c: drivers/media/mfc/hakios.mfc_encode.h against a model of the video codec block's firmware (run
 * tools/mfc-encode-test.sh). The model knows the protocol and not H.264: at each command it looks at what the registers
 * say, and holds the session to what the header of that file claims. Every buffer the block is given must lie in the
 * session's memory, on a page, as large as the firmware wants it, and over no other; and nothing may be asked out of turn.
 * It is written from the commands as danstronics' phone answered them, not a recording of one.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.mfc_encode.h"

#define BASE    0x2000000u

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL %s:%d: ", __func__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static struct model {
	uint32_t reg[0x10000 / 4];
	uint32_t bytes;                         /* of the session's memory */
	uint32_t state, commands, closes, pictures;
	uint32_t dpbs, scratch, header, out_bytes, out_type;    /* what it answers */
	uint32_t refuse, silent, odd;           /* the number of the command that is refused, not answered, answered wrongly */
	uint32_t cleared_at, cleared_bytes;
	uint32_t ms;
	bool patient;
} M;

struct piece { const char *name; uint32_t at, bytes; };
static struct piece pieces[64];
static unsigned npieces;

static uint32_t R(uint32_t reg) { return M.reg[reg / 4]; }

static void
piece(const char *name, uint32_t at, uint32_t bytes)
{
	CHECK(at >= BASE && bytes <= M.bytes && at - BASE <= M.bytes - bytes, "%s: %u bytes at %#x is outside the session's memory", name, bytes, at);
	CHECK((at & 0xfff) == 0 || !strcmp(name, "chroma source"), "%s at %#x is on no page", name, at);
	for (unsigned i = 0; i < npieces; i++) {
		CHECK(at >= pieces[i].at + pieces[i].bytes || pieces[i].at >= at + bytes, "%s at %#x lies over %s", name, at, pieces[i].name);
	}
	pieces[npieces++] = (struct piece){ name, at, bytes };
}

static uint32_t up(uint32_t x, uint32_t a) { return (x + a - 1) / a * a; }

static uint32_t
m_rd(void *ctx, uint32_t reg)
{
	(void)ctx;
	switch (reg) {
	case MFC_R_RET_INSTANCE_ID: return 7;
	case MFC_R_E_NUM_DPB: return M.dpbs;
	case MFC_R_E_MIN_SCRATCH: return M.scratch;
	case MFC_R_E_BYTES: return M.state == 2 ? M.header : M.out_bytes;
	case MFC_R_E_SLICE_TYPE: return M.out_type;
	default: return R(reg);
	}
}

static void
m_wr(void *ctx, uint32_t reg, uint32_t value)
{
	(void)ctx;
	CHECK(reg < 0x10000 && (reg & 3) == 0, "a write to %#x", reg);
	M.reg[reg / 4] = value;
}

static void
m_clear(void *ctx, uint32_t at, uint32_t bytes)
{
	(void)ctx;
	M.cleared_at = at;
	M.cleared_bytes = bytes;
}

static uint32_t
m_answer(void *ctx, uint32_t ms, bool patient, uint32_t *error)
{
	const uint32_t command = R(MFC_R_HOST2RISC_CMD), n = ++M.commands;
	const uint32_t w = R(MFC_R_E_WIDTH), h = R(MFC_R_E_HEIGHT), mw = (w + 15) / 16, mh = (h + 15) / 16;

	(void)ctx;
	M.ms = ms;
	M.patient = patient;
	*error = 0;
	CHECK(R(MFC_R_HOST2RISC_INT) == 1 && R(MFC_R_RISC2HOST_CMD) == 0, "command %u is not rung, or an old answer stands", command);
	M.reg[MFC_R_HOST2RISC_INT / 4] = 0;
	if (command != MFC_H2R_OPEN_INSTANCE) CHECK(R(MFC_R_INSTANCE_ID) == 7, "command %u for instance %u", command, R(MFC_R_INSTANCE_ID));
	if (n == M.silent) return 0;
	if (n == M.odd) return MFC_R2H_FIELD_DONE;
	if (n == M.refuse) { *error = 0x39; return MFC_R2H_ERR; }
	switch (command) {
	case MFC_H2R_OPEN_INSTANCE:
		CHECK(M.state == 0 && R(MFC_R_CODEC_TYPE) == 20, "an open in state %u for codec %u", M.state, R(MFC_R_CODEC_TYPE));
		piece("context", R(MFC_R_CONTEXT_MEM_ADDR), R(MFC_R_CONTEXT_MEM_SIZE));
		CHECK(R(MFC_R_CONTEXT_MEM_SIZE) >= 0x19000 && M.cleared_at == R(MFC_R_CONTEXT_MEM_ADDR) && M.cleared_bytes == R(MFC_R_CONTEXT_MEM_SIZE), "a context too small or not cleared");
		M.state = 1;
		return MFC_R2H_OPEN_INSTANCE;
	case MFC_H2R_SEQ_HEADER:
		CHECK(M.state == 1, "a header in state %u", M.state);
		CHECK(R(MFC_R_E_CROP_WIDTH) == w && R(MFC_R_E_CROP_HEIGHT) == h && w && h, "a crop of %ux%u of %ux%u", R(MFC_R_E_CROP_WIDTH), R(MFC_R_E_CROP_HEIGHT), w, h);
		piece("stream", R(MFC_R_E_STREAM_ADDR), R(MFC_R_E_STREAM_SIZE));
		M.state = 2;
		return MFC_R2H_SEQ_DONE;
	case MFC_H2R_INIT_BUFFERS:
		CHECK(M.state == 2, "buffers in state %u", M.state);
		piece("scratch", R(MFC_R_E_SCRATCH_ADDR), R(MFC_R_E_SCRATCH_SIZE));
		CHECK(R(MFC_R_E_SCRATCH_SIZE) >= M.scratch, "a scratch of %u, %u wanted", R(MFC_R_E_SCRATCH_SIZE), M.scratch);
		for (uint32_t i = 0; i < M.dpbs; i++) {
			piece("luma", R(MFC_R_E_LUMA_DPB0 + 4 * i), up(w, 64) * up(h, 32) + 64);
			piece("chroma", R(MFC_R_E_CHROMA_DPB0 + 4 * i), up(w, 64) * up(h, 32) / 2 + 64);
			piece("motion", R(MFC_R_E_ME_BUFFER0 + 4 * i), (mw + 3) * (mh + 3) * 8 + (mw * mh + 63) / 64 * 32 + (mh * 64 + 2304) * (mw + 7) / 8);
		}
		piece("motion of HEVC", R(MFC_R_E_TMV_BUFFER0), 4096);
		CHECK(R(MFC_R_E_TMV_BUFFER1) == R(MFC_R_E_TMV_BUFFER0), "the second buffer of HEVC's motion");
		M.state = 3;
		return MFC_R2H_INIT_BUFFERS;
	case MFC_H2R_NAL_START:
		CHECK(M.state == 3, "a picture in state %u", M.state);
		CHECK(patient, "a picture's answer spun for");
		CHECK(R(MFC_R_E_FIRST_STRIDE) == up(w, 64) && R(MFC_R_E_SECOND_STRIDE) == up(w, 64), "rows of %u and %u bytes", R(MFC_R_E_FIRST_STRIDE), R(MFC_R_E_SECOND_STRIDE));
		if (M.pictures++ == 0) {
			piece("luma source", R(MFC_R_E_SOURCE_FIRST), up(w, 64) * up(h, 16));
			piece("chroma source", R(MFC_R_E_SOURCE_SECOND), up(w, 64) * up(h, 16) / 2);
		}
		CHECK(R(MFC_R_E_PICTURE_TAG) == M.pictures, "picture %u has tag %u", M.pictures, R(MFC_R_E_PICTURE_TAG));
		CHECK(R(MFC_R_E_STREAM_ADDR) == pieces[1].at && R(MFC_R_E_STREAM_SIZE) == pieces[1].bytes && R(MFC_R_E_STREAM_OFFSET) == 0, "the stream is elsewhere");
		return MFC_R2H_FRAME_DONE;
	case MFC_H2R_CLOSE_INSTANCE:
		CHECK(M.state != 0, "a close of nothing");
		M.state = 0;
		M.closes++;
		return MFC_R2H_CLOSE_INSTANCE;
	}
	CHECK(0, "command %u", command);
	return 0;
}

static const struct mfc_io io = { NULL, m_rd, m_wr, m_answer, m_clear, NULL };

static void
fresh(uint32_t bytes)
{
	memset(&M, 0, sizeof(M));
	M.bytes = bytes;
	M.dpbs = 2;
	M.scratch = 0x4c123;
	M.header = 40;
	M.out_bytes = 1000;
	M.out_type = MFC_ENCODE_I;
	npieces = 0;
}

static struct mfc_encode_parameters
of(uint32_t w, uint32_t h)
{
	return (struct mfc_encode_parameters){ .width = w, .height = h, .fps = 30, .bitrate = 10000000, .gop = 30, .profile = 2 };
}

static void
sizes(void)
{
	static const uint16_t s[][2] = { { 64, 64 }, { 176, 144 }, { 640, 360 }, { 1280, 720 }, { 720, 1280 }, { 1504, 1128 }, { 1920, 1080 }, { 1080, 1920 }, { 1920, 1088 }, { 66, 1918 } };

	for (unsigned i = 0; i < sizeof(s) / sizeof(s[0]); i++) {
		struct mfc_encode_parameters p = of(s[i][0], s[i][1]);
		struct mfc_encode e = { 0 };
		struct mfc_encode_result r;
		const uint32_t bytes = mfc_encode_bytes(&p);

		fresh(bytes);
		M.dpbs = 3;
		M.scratch = 3u << 20;               /* all that was counted: it must be enough */
		CHECK(mfc_encode_open(&e, &io, &p, BASE, bytes) == 0 && e.state == MFC_S_RUNNING && e.header_bytes == 40, "%ux%u does not open", p.width, p.height);
		CHECK(mfc_encode_picture(&e, &io, false, 0, &r) == 0 && r.bytes == 1000 && r.type == MFC_ENCODE_I, "%ux%u: a picture", p.width, p.height);
		CHECK(e.y_at == R(MFC_R_E_SOURCE_FIRST) && e.uv_at == R(MFC_R_E_SOURCE_SECOND), "the client writes elsewhere than the block reads");
		CHECK(mfc_encode_close(&e, &io) == 0 && e.state == MFC_S_CLOSED && M.closes == 1, "%ux%u does not close", p.width, p.height);
	}
	CHECK(mfc_encode_bytes(&(struct mfc_encode_parameters){ .width = 1920, .height = 1080 }) <= 24u << 20, "1080p wants %u bytes", mfc_encode_bytes(&(struct mfc_encode_parameters){ .width = 1920, .height = 1080 }));
}

static void
parameters(void)
{
	static const struct { uint32_t w, h, fps, rate, gop, profile, level; } no[] = {
		{ 62, 64, 30, 1000000, 30, 2, 0 }, { 64, 62, 30, 1000000, 30, 2, 0 }, { 1281, 720, 30, 1000000, 30, 2, 0 }, { 1280, 721, 30, 1000000, 30, 2, 0 },
		{ 1922, 64, 30, 1000000, 30, 2, 0 }, { 64, 1922, 30, 1000000, 30, 2, 0 }, { 1920, 1090, 30, 1000000, 30, 2, 0 }, { 1280, 720, 0, 1000000, 30, 2, 0 },
		{ 1280, 720, 241, 1000000, 30, 2, 0 }, { 1280, 720, 30, 9999, 30, 2, 0 }, { 1280, 720, 30, 100000001, 30, 2, 0 }, { 1280, 720, 30, 1000000, 65536, 2, 0 },
		{ 1280, 720, 30, 1000000, 30, 3, 0 }, { 1280, 720, 30, 1000000, 30, 2, 52 },
	};
	static const struct { uint32_t w, h, fps, level; } levels[] = { { 1280, 720, 30, 31 }, { 1280, 720, 60, 32 }, { 1920, 1080, 30, 40 }, { 1920, 1080, 60, 42 } };
	struct mfc_encode e = { 0 };
	struct mfc_encode_parameters p;

	fresh(64u << 20);
	for (unsigned i = 0; i < sizeof(no) / sizeof(no[0]); i++) {
		p = (struct mfc_encode_parameters){ no[i].w, no[i].h, no[i].fps, no[i].rate, no[i].gop, no[i].profile, no[i].level, 0 };
		CHECK(mfc_encode_open(&e, &io, &p, BASE, 64u << 20) == EINVAL && M.commands == 0, "parameters %u are taken", i);
	}
	p = of(1280, 720);
	CHECK(mfc_encode_open(&e, &io, &p, BASE + 1, 64u << 20) == EINVAL && mfc_encode_open(&e, &io, &p, 0, 64u << 20) == EINVAL &&
	      mfc_encode_open(&e, &io, &p, 0xfff00000u, 64u << 20) == EINVAL && M.commands == 0, "memory that is none is taken");
	for (unsigned i = 0; i < 4; i++) {
		p = of(levels[i].w, levels[i].h);
		p.fps = levels[i].fps;
		p.profile = i % 3;
		p.signal = 0x83010101u;
		fresh(64u << 20);
		CHECK(mfc_encode_open(&e, &io, &p, BASE, 64u << 20) == 0, "level %u", levels[i].level);
		CHECK(R(MFC_R_E_PROFILE) == (levels[i].level << 8 | i % 3), "level and profile %#x", R(MFC_R_E_PROFILE));
		CHECK(R(MFC_R_E_FRAME_RATE) == (p.fps << 16 | 1) && R(MFC_R_E_BIT_RATE) == 10000000 && R(MFC_R_E_GOP) == (1u << 19 | 30) && R(MFC_R_E_VIDEO_SIGNAL) == 0x83010101u, "rates, pictures or colours");
		CHECK(R(MFC_R_E_H264_OPTIONS) == (i % 3 == 0 ? 1u << 26 : i % 3 == 1 ? 1u : 0x3001u), "options %#x of profile %u", R(MFC_R_E_H264_OPTIONS), i % 3);
		CHECK(mfc_encode_open(&e, &io, &p, BASE, 64u << 20) == EBUSY, "a second session over the first");
		CHECK(mfc_encode_close(&e, &io) == 0, "close");
	}
}

static void
pictures(void)
{
	struct mfc_encode e = { 0 };
	struct mfc_encode_parameters p = of(1280, 720);
	struct mfc_encode_result r;

	fresh(64u << 20);
	CHECK(mfc_encode_picture(&e, &io, false, 0, &r) == ENXIO && M.commands == 0, "a picture without a session");
	CHECK(mfc_encode_open(&e, &io, &p, BASE, 64u << 20) == 0, "open");
	CHECK(mfc_encode_picture(&e, &io, true, 0, &r) == 0 && R(MFC_R_E_INSERTION) == 1 && R(MFC_R_E_PARAM_CHANGE) == 0, "an IDR picture asked for");
	CHECK(mfc_encode_picture(&e, &io, false, 10000000, &r) == 0 && R(MFC_R_E_INSERTION) == 0 && R(MFC_R_E_PARAM_CHANGE) == 0, "the next is asked to be one too, or the same rate is a change");
	CHECK(mfc_encode_picture(&e, &io, false, 5000000, &r) == 0 && R(MFC_R_E_BIT_RATE) == 5000000 && R(MFC_R_E_PARAM_CHANGE) == 4, "a new rate");
	CHECK(mfc_encode_picture(&e, &io, false, 5000000, &r) == 0 && R(MFC_R_E_PARAM_CHANGE) == 0, "a rate changed twice");
	CHECK(mfc_encode_picture(&e, &io, false, 1, &r) == 0 && R(MFC_R_E_BIT_RATE) == 5000000 && R(MFC_R_E_PARAM_CHANGE) == 0, "a rate of 1 taken");
	M.refuse = M.commands + 1;
	CHECK(mfc_encode_picture(&e, &io, false, 0, &r) == EBADMSG && e.state == MFC_S_RUNNING && e.error_code == 0x39 && r.bytes == 0, "a refused picture");
	M.pictures++;                                           /* (the model did not count it, the session's tag did) */
	CHECK(mfc_encode_picture(&e, &io, false, 0, &r) == 0, "the picture after a refused one");
	M.out_bytes = MFC_ENCODE_STREAM + 1;
	CHECK(mfc_encode_picture(&e, &io, false, 0, &r) == EIO && e.state == MFC_S_DEAD && r.bytes == 0, "a length longer than the buffer");
	CHECK(mfc_encode_picture(&e, &io, false, 0, &r) == EIO && mfc_encode_close(&e, &io) == EIO && mfc_encode_open(&e, &io, &p, BASE, 64u << 20) == EIO, "a dead block goes on");
}

/* each command refused, unanswered, answered wrongly; each of the header's answers out of range; memory a little too small */
static void
errors(void)
{
	const struct mfc_encode_parameters p = of(1280, 720);
	const uint32_t bytes = mfc_encode_bytes(&p);

	for (uint32_t n = 1; n <= 3; n++) {
		for (int how = 0; how < 3; how++) {
			struct mfc_encode e = { 0 };

			fresh(bytes);
			*(how == 0 ? &M.refuse : how == 1 ? &M.silent : &M.odd) = n;
			int got = mfc_encode_open(&e, &io, &p, BASE, bytes);
			CHECK(got == (how == 0 ? EBADMSG : EIO) && e.state == (how == 0 ? MFC_S_CLOSED : MFC_S_DEAD), "command %u, %d: errno %d, state %d", n, how, got, e.state);
			CHECK(M.closes == (how == 0 && n > 1), "command %u, %d: %u closes", n, how, M.closes);
			CHECK(M.ms >= 1000, "only %u ms for an answer", M.ms);
		}
	}
	for (int i = 0; i < 6; i++) {
		struct mfc_encode e = { 0 };

		fresh(bytes);
		if (i == 0) M.header = 0;
		if (i == 1) M.header = 257;
		if (i == 2) M.dpbs = 0;
		if (i == 3) M.dpbs = 17;
		if (i == 4) M.scratch = (16u << 20) + 1;
		if (i == 5) M.scratch = 0xffffff01u;
		CHECK(mfc_encode_open(&e, &io, &p, BASE, bytes) == EBADMSG && e.state == MFC_S_CLOSED && M.closes == 1 && M.commands == 3, "the firmware's answer %d is taken", i);
	}
	uint32_t opened = 0, refused = 0;
	for (uint32_t room = 4096; room <= bytes; room += 4096 * 7) {
		struct mfc_encode e = { 0 };

		fresh(room);
		int got = mfc_encode_open(&e, &io, &p, BASE, room);
		CHECK(got == 0 || got == ENOMEM, "%u bytes: errno %d", room, got);
		opened += got == 0;
		refused += got == ENOMEM;
		CHECK(got == 0 || e.state == MFC_S_CLOSED, "%u bytes: left open", room);
	}
	CHECK(opened > 0 && refused > 0, "%u sessions, %u refused for want of memory", opened, refused);
	struct mfc_encode e = { 0 };
	fresh(bytes);
	CHECK(mfc_encode_open(&e, &io, &p, BASE, bytes) == 0, "open");
	M.refuse = M.commands + 1;
	CHECK(mfc_encode_close(&e, &io) == EIO && e.state == MFC_S_DEAD, "a refused close forgotten");
}

int
main(void)
{
	sizes();
	parameters();
	pictures();
	errors();
	if (failures) {
		printf("mfc-encode-test: %d FAILED\n", failures);
		return 1;
	}
	printf("mfc-encode-test: 10 sizes, parameters, pictures, each command refused, silent and wrong: all as it should be\n");
	return 0;
}
