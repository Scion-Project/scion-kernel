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
 * This file holds parts 1 and 3 and what all parts share; parts 2, 4, and 5 with 6 are tools/mfc-stream/made.c,
 * memory.c and firmware.c, built into the one program.
 *
 * usage: mfc_stream_test [IMAGE EXPECTED_FILE | IMAGE --errno N | IMAGE --fault NAME]
 */
#include "mfc-stream/test.h"
#include "mfc-stream/recorded.h"

#include "hakios.mfc_selftest.h"

#define selftest_stream mfc_selftest_h264

int failures, checks;

/* ---- a bit writer, so that the parameter sets of part 2 are written by other code than reads them ---- */

void
w_u(struct w *w, uint32_t n, uint32_t v)
{
	for (uint32_t i = n; i-- > 0;) {
		if (w->n >= sizeof(w->bits)) {
			abort();
		}
		w->bits[w->n++] = (v >> i) & 1;
	}
}

void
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

void
w_se(struct w *w, int32_t v)
{
	w_ue(w, v > 0 ? (uint32_t)(2 * v - 1) : (uint32_t)(-2 * (int64_t)v));
}

/* the NAL unit: header bytes, the payload with its stop bit and alignment, emulation prevention bytes put in; its length */
size_t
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

uint32_t
rnd(uint32_t below)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 7;
	rng_state ^= rng_state << 17;
	return below == 0 ? 0 : (uint32_t)((rng_state >> 11) % below);
}

/* a copy in a block of exactly `bytes`, so that the sanitizer sees a read at buf[bytes] */
uint8_t *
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
	test_nal();
	printf("mfc_stream_test: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
