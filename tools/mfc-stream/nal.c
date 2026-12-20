// SPDX-License-Identifier: MIT-0
/*
 * tools/mfc-stream/nal.c: part 7 of tools/mfc_stream_test.c: drivers/media/mfc/hakios.mfc_nal.h, what an access unit is
 * to a session (a sync frame or not) and which HEVC RASL pictures are withheld from the block. Every NAL type of both
 * standards against tables written out here by hand from the standards' own (H.264 table 7-1, H.265 table 7-1), and
 * the gate over streams in decode order with the answer a conforming decoder gives. And the drivers' self-test streams
 * (hakios.mfc_selftest.h): their tables against their bytes, and their headers through the reader.
 */
#include "mfc-stream/test.h"
#include "hakios.mfc_nal.h"
#include "hakios.mfc_selftest.h"

/* the access unit of one slice NAL of HEVC type `type` (two header bytes; only the first is read) */
static uint32_t
hevc(uint32_t type)
{
	return mfc_nal_flags(MFC_NAL_HEVC, (uint8_t)(type << 1));
}

/*
 * A stream of HEVC slice types in decode order through a gate that starts `fresh`; `fault_at` (or -1): a fault is
 * reported after that access unit. `want`: 'd' where the access unit is to be dropped, 't' where it is taken.
 */
static void
gate_run(const char *name, const uint8_t *types, const char *want, int fault_at)
{
	struct mfc_au_gate g;

	mfc_au_gate_start(&g);
	for (int i = 0; want[i] != 0; i++) {
		const bool take = mfc_au_gate_take(&g, hevc(types[i]));

		CHECK(take == (want[i] == 't'), "%s: access unit %d (type %u) %s", name, i, types[i], take ? "taken" : "dropped");
		if (i == fault_at) {
			mfc_au_gate_fault(&g);
		}
	}
}

/* a self-test stream's tables against its bytes: six access units, each one slice, the first a sync frame with the parameter sets before it */
static void
selftest(uint32_t codec, size_t bytes, uint32_t header_wanted)
{
	const struct mfc_selftest t = mfc_selftest_of(codec);
	const uint32_t header = mfc_selftest_header_bytes(codec);
	struct mfc_stream_info s;
	uint8_t *copy;

	CHECK(t.units[0] == 0 && t.units[MFC_SELFTEST_FRAMES] == bytes, "%s: the units' ends: %u", t.name, t.units[MFC_SELFTEST_FRAMES]);
	CHECK(header == header_wanted, "%s: a header of %u bytes", t.name, header);
	for (uint32_t u = 0; u < MFC_SELFTEST_FRAMES; u++) {
		uint32_t slices = 0, au = 0, at = u == 0 ? header : t.units[u];

		CHECK(t.units[u] < t.units[u + 1] && t.units[u + 1] <= bytes, "%s: unit %u's end", t.name, u);
		CHECK(at + 4 < t.units[u + 1] && t.stream[at] == 0 && t.stream[at + 1] == 0 && (t.stream[at + 2] == 1 || (t.stream[at + 2] == 0 &&
		    t.stream[at + 3] == 1)), "%s: unit %u does not start with a start code", t.name, u);
		for (uint32_t i = at; i + 3 < t.units[u + 1]; i++) {
			if (t.stream[i] == 0 && t.stream[i + 1] == 0 && t.stream[i + 2] == 1) {
				const uint32_t f = mfc_nal_flags(codec, t.stream[i + 3]);

				slices += (f & MFC_AU_PICTURE) != 0;
				au |= f;
			}
		}
		CHECK(slices == 1, "%s: unit %u has %u slices", t.name, u, slices);
		CHECK(((au & MFC_AU_SYNC) != 0) == (u == 0), "%s: unit %u: sync %u", t.name, u, au & MFC_AU_SYNC);
		CHECK(!(au & (MFC_AU_LEADING | MFC_AU_OPEN)), "%s: unit %u is a leading or an open picture", t.name, u);
	}
	/* the header alone, in a block of exactly its size, is what the drivers give the reader */
	copy = exact(t.stream, header);
	CHECK(mfc_stream_probe(codec, copy, header, &s) == 0, "%s: the header is not read", t.name);
	CHECK(s.width == MFC_SELFTEST_WIDTH && s.height == MFC_SELFTEST_HEIGHT && s.shown_width == s.width && s.shown_height == s.height &&
	    s.depth_luma == 8 && s.depth_chroma == 8 && s.chroma == 1 && !s.interlaced, "%s: %ux%u", t.name, s.width, s.height);
	CHECK(mfc_stream_verdict_zc(&s, 26u << 20, 4u << 20) == MFC_TAKE, "%s: the self-test stream is not taken", t.name);
	free(copy);
}

void
test_nal(void)
{
	selftest(MFC_STREAM_H264, sizeof(mfc_selftest_h264), 36);
	selftest(MFC_STREAM_HEVC, sizeof(mfc_selftest_hevc), 82);
	/* H.264: 1 a slice, 2 to 4 partitions, 5 an IDR slice; everything else is no picture. The top three bits are not the type's. */
	for (uint32_t b = 0; b < 256; b++) {
		const uint32_t type = b & 0x1f, f = mfc_nal_flags(MFC_NAL_H264, (uint8_t)b);
		const uint32_t want = type == 5 ? MFC_AU_PICTURE | MFC_AU_SYNC : (type >= 1 && type <= 4) ? MFC_AU_PICTURE : 0;

		CHECK(f == want, "H.264 first byte %#x (type %u): %#x, not %#x", b, type, f, want);
	}
	/* HEVC, by type: T trailing or sub-layer (0 to 5), D RADL (6, 7), R RASL (8, 9), B BLA (16 to 18), I IDR (19, 20), C CRA (21), - no picture */
	static const char kinds[64 + 1] = "TTTTTTDDRR------BBBIIC----------" "--------------------------------";
	for (uint32_t type = 0; type < 64; type++) {
		for (uint32_t low = 0; low < 2; low++) {        /* the bit below the type is the layer id's top bit: not the type's */
			const uint32_t f = mfc_nal_flags(MFC_NAL_HEVC, (uint8_t)(type << 1 | low));
			const char k = kinds[type];
			const uint32_t want = k == 'T' ? MFC_AU_PICTURE : k == 'D' ? MFC_AU_PICTURE | MFC_AU_LEADING :
			    k == 'R' ? MFC_AU_PICTURE | MFC_AU_LEADING | MFC_AU_RASL : k == 'B' || k == 'C' ? MFC_AU_PICTURE | MFC_AU_SYNC | MFC_AU_OPEN :
			    k == 'I' ? MFC_AU_PICTURE | MFC_AU_SYNC : 0;

			CHECK(f == want, "HEVC type %u: %#x, not %#x", type, f, want);
		}
	}
	/* the forbidden bit set (first byte 0x80 and up) names types 32 and up to the shift: none is a picture */
	CHECK(mfc_nal_flags(MFC_NAL_HEVC, 0x80 | (19 << 1)) != 0, "the forbidden bit is not the type's: IDR all the same");

	/* the gate */
	{
		/* a session that starts at an IDR picture: nothing is ever dropped, RASL or not (there are none after an IDR, but a decoder would decode them) */
		static const uint8_t a[] = { 19, 1, 1, 21, 9, 8, 1, 1 };
		gate_run("from an IDR, then a CRA in the stream", a, "tttttttt", -1);
		/* a session that starts at a CRA picture: its RASL pictures dropped, its RADL ones kept, until the first trailing picture; RASL after that (of a later CRA) decode */
		static const uint8_t b[] = { 21, 9, 7, 8, 1, 0, 21, 9, 1 };
		gate_run("from a CRA", b, "tdtdttttt", -1);
		/* a BLA picture is the same wherever it is met first */
		static const uint8_t c[] = { 16, 8, 9, 1 };
		gate_run("from a BLA", c, "tddt", -1);
		/* an error, then a CRA: its RASL pictures lean on what was damaged */
		static const uint8_t d[] = { 19, 1, 1, 21, 9, 1, 21, 9, 1 };
		gate_run("a fault before a CRA", d, "ttttdtttt", 1);
		/* an error, then an IDR: sound again, and a later CRA's RASL pictures decode */
		static const uint8_t e[] = { 19, 1, 20, 1, 21, 8, 1 };
		gate_run("a fault before an IDR", e, "ttttttt", 1);
		/* a fault after the CRA's own RASL pictures does not reach back, and the next CRA sees it */
		static const uint8_t f[] = { 19, 21, 9, 1, 21, 9, 1 };
		gate_run("a fault after a CRA's leading pictures", f, "ttttttt", 6);
		gate_run("a fault between two CRAs", f, "tttttdt", 3);
		/* a session that starts in the middle (no sync frame yet): nothing is withheld by the gate; the first CRA still counts as the start */
		static const uint8_t h[] = { 1, 1, 21, 9, 1 };
		gate_run("from a trailing picture", h, "ttttt", -1);
		/* the withholding ends at the first picture that is not a leading one: a RASL type met after it (no conforming stream has one) is the block's */
		static const uint8_t k[] = { 21, 9, 1, 9 };
		gate_run("past the leading pictures", k, "tdtt", -1);
	}
	{
		/* times: a stream that goes on, then a seek back to a CRA, a seek far ahead, and a sync frame with no time */
		struct mfc_au_gate g;
		static const struct { uint8_t type; int known; int64_t us; char want; } run[] = {
			{ 19, 1, 0, 't' }, { 1, 1, 80000, 't' }, { 1, 1, 40000, 't' },
			{ 21, 1, 200000, 't' }, { 9, 1, 120000, 't' }, { 8, 1, 160000, 't' }, { 1, 1, 240000, 't' },     /* goes on: RASL decode */
			{ 21, 1, 200000, 't' }, { 9, 1, 120000, 'd' }, { 7, 1, 160000, 't' }, { 1, 1, 240000, 't' },     /* the same CRA again: a seek back */
			{ 21, 1, 9000000, 't' }, { 9, 1, 8960000, 'd' }, { 1, 1, 9040000, 't' },                          /* far ahead */
			{ 21, 1, 9200000, 't' }, { 9, 1, 9120000, 't' }, { 1, 1, 9240000, 't' },                          /* goes on */
			{ 21, 0, 9300000, 't' }, { 9, 0, 0, 'd' }, { 1, 0, 0, 't' },                                     /* no time (the number is not read): taken for a seek */
			{ 19, 1, 9240000, 't' },
			{ 21, 1, 9240000 + MFC_AU_JOIN_US, 't' }, { 9, 1, 9300000, 't' }, { 1, 1, 11000000, 't' },        /* exactly the limit after the latest: goes on */
			{ 21, 1, 11000001 + MFC_AU_JOIN_US, 't' }, { 9, 1, 11000000, 'd' },                               /* a microsecond past it */
			{ 21, 1, 11000001 + MFC_AU_JOIN_US, 't' }, { 9, 1, 11000000, 'd' },                               /* at the latest time itself: not later, a seek */
		};

		mfc_au_gate_start(&g);
		for (unsigned i = 0; i < sizeof(run) / sizeof(run[0]); i++) {
			bool take;

			mfc_au_gate_stamp(&g, hevc(run[i].type), run[i].known, run[i].us);
			take = mfc_au_gate_take(&g, hevc(run[i].type));
			CHECK(take == (run[i].want == 't'), "times: access unit %u (type %u at %lld) %s", i, run[i].type, (long long)run[i].us,
			    take ? "taken" : "dropped");
		}
		/* an access unit with no picture has no time to give */
		mfc_au_gate_start(&g);
		mfc_au_gate_stamp(&g, 0, true, 5000000);
		CHECK(!g.timed, "parameter sets alone set no time");
	}
	{
		/* access units with no slice (parameter sets alone) change nothing */
		struct mfc_au_gate g;

		mfc_au_gate_start(&g);
		CHECK(mfc_au_gate_take(&g, 0) && g.fresh, "an access unit with no picture is taken and the session is still fresh");
		CHECK(mfc_au_gate_take(&g, hevc(21)) && !mfc_au_gate_take(&g, hevc(8)), "then a CRA and its RASL picture: dropped");
		/* H.264 is never gated */
		mfc_au_gate_start(&g);
		CHECK(mfc_au_gate_take(&g, mfc_nal_flags(MFC_NAL_H264, 0x41)) && mfc_au_gate_take(&g, mfc_nal_flags(MFC_NAL_H264, 0x65)) &&
		    mfc_au_gate_take(&g, mfc_nal_flags(MFC_NAL_H264, 0x01)), "H.264 access units are all taken");
	}
}
