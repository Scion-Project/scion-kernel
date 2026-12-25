/*
 * SPDX-License-Identifier: MIT-0
 *
 * h264_avcc.h (start codes to lengths, the 'avcC' record) and camera_film.h (a film's size, the pictures left out) on this
 * machine: known streams against bytes written out by hand, no room at every length, and random bytes against a plain
 * reading of the same rules. Every buffer is allocated at its exact length, for the address sanitizer.
 */
#include <stdio.h>
#include <stdlib.h>

#include "camera_film.h"
#include "h264_avcc.h"

static unsigned long checks;

#define CHECK(c) do { checks++; if (!(c)) { fprintf(stderr, "h264_avcc_test: line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

static uint32_t
lengths(const uint8_t *in, uint32_t bytes, uint8_t *want_out, uint32_t room)
{
	uint8_t *exact = malloc(bytes ? bytes : 1), *out = malloc(room ? room : 1);
	uint32_t n;

	memcpy(exact, in, bytes);
	n = h264_with_lengths(exact, bytes, out, room);
	CHECK(n <= room);
	memcpy(want_out, out, n);
	free(exact);
	free(out);
	return n;
}

static void
known_streams(void)
{
	/* a delimiter, both sets, two slices (one with 00 00 03 in it and zeros behind), filler */
	static const uint8_t in[] = {
		0, 0, 0, 1, 0x09, 0x10, 0, 0, 0, 1, 0x67, 100, 0, 31, 0xac, 0, 0, 0, 1, 0x68, 0xee, 0x3c,
		0, 0, 1, 0x65, 0x88, 0, 0, 3, 1, 0x80, 0, 0, 0, 0, 1, 0x41, 0x9a, 0, 0, 1, 0x0c, 0xff, 0x80,
	};
	static const uint8_t want[] = { 0, 0, 0, 7, 0x65, 0x88, 0, 0, 3, 1, 0x80, 0, 0, 0, 2, 0x41, 0x9a };
	static const uint8_t record[] = {
		1, 100, 0, 31, 0xff, 0xe1, 0, 5, 0x67, 100, 0, 31, 0xac, 1, 0, 3, 0x68, 0xee, 0x3c, 0xfd, 0xf8, 0xf8, 0,
	};
	uint8_t out[256], header[256];
	uint32_t n;

	n = lengths(in, sizeof(in), out, sizeof(out));
	CHECK(n == sizeof(want) && memcmp(out, want, n) == 0);
	for (uint32_t room = 0; room < sizeof(want); room++) {          /* all of a picture or none of it */
		CHECK(lengths(in, sizeof(in), out, room) == 0);
	}
	CHECK(lengths(in, sizeof(in), out, sizeof(want)) == sizeof(want));

	n = h264_avcc(in, 22, header, sizeof(record));
	CHECK(n == sizeof(record) && memcmp(header, record, n) == 0);
	for (uint32_t room = 0; room < sizeof(record); room++) {
		uint8_t *small = malloc(room ? room : 1);

		CHECK(h264_avcc(in, 22, small, room) == 0);
		free(small);
	}
	/* main: no tail; one set alone, and a set too short to say its profile: no record */
	static const uint8_t mainp[] = { 0, 0, 1, 0x67, 77, 0, 30, 0, 0, 1, 0x68, 0xce };
	static const uint8_t want_main[] = { 1, 77, 0, 30, 0xff, 0xe1, 0, 4, 0x67, 77, 0, 30, 1, 0, 2, 0x68, 0xce };

	n = h264_avcc(mainp, sizeof(mainp), header, sizeof(header));
	CHECK(n == sizeof(want_main) && memcmp(header, want_main, n) == 0);
	CHECK(h264_avcc(mainp, 7, header, sizeof(header)) == 0);
	CHECK(h264_avcc(mainp + 7, 5, header, sizeof(header)) == 0);
	static const uint8_t cut[] = { 0, 0, 1, 0x67, 77, 1, 0, 0, 1, 0x68, 0xce };
	CHECK(h264_avcc(cut, sizeof(cut), header, sizeof(header)) == 0);

	/* a long set: its length has a high byte */
	uint8_t *longer = calloc(1, 400), *big = malloc(500);

	memset(longer, 0x55, 400);
	memcpy(longer, (const uint8_t[]){ 0, 0, 1, 0x67, 66, 0, 30 }, 7);
	memcpy(longer + 320, (const uint8_t[]){ 0, 0, 1, 0x68 }, 4);
	n = h264_avcc(longer, 400, big, 500);
	CHECK(n == 8 + 317 + 3 + 77 && big[6] == 1 && big[7] == 61);
	free(longer);
	free(big);
}

/* the same rules read byte by byte: a start code ends the unit before it */
static uint32_t
plainly(const uint8_t *in, uint32_t bytes, uint8_t *out)
{
	uint32_t n = 0, from = 0;
	bool within = false;

	for (uint32_t i = 0; i <= bytes; i++) {
		const bool code = i + 3 <= bytes && in[i] == 0 && in[i + 1] == 0 && in[i + 2] == 1;

		if (!code && i != bytes) {
			continue;
		}
		if (within) {
			uint32_t end = i;

			while (end > from && in[end - 1] == 0) {
				end--;
			}
			const uint32_t size = end - from, kind = size ? in[from] & 31 : 0;

			if (kind != 0 && kind != 7 && kind != 8 && kind != 9 && kind != 12) {
				out[n] = 0;
				out[n + 1] = (uint8_t)(size >> 16);
				out[n + 2] = (uint8_t)(size >> 8);
				out[n + 3] = (uint8_t)size;
				memcpy(out + n + 4, in + from, size);
				n += 4 + size;
			}
		}
		if (code) {
			within = true;
			from = i + 3;
			i += 2;
		}
	}
	return n;
}

static void
random_streams(void)
{
	static const uint8_t common[8] = { 0, 0, 0, 1, 1, 0x65, 0x67, 0x68 };
	uint8_t in[128], out[1024], want[1024];

	srand(27);
	for (int round = 0; round < 200000; round++) {
		const uint32_t bytes = (uint32_t)rand() % sizeof(in);

		for (uint32_t i = 0; i < bytes; i++) {
			in[i] = rand() % 4 ? common[rand() % 8] : (uint8_t)rand();
		}
		const uint32_t n = lengths(in, bytes, out, 600), w = plainly(in, bytes, want);
		uint8_t *header = malloc(bytes ? bytes : 1), record[40];

		CHECK(n == w && memcmp(out, want, n) == 0);
		memcpy(header, in, bytes);
		CHECK(h264_avcc(header, bytes, record, sizeof(record)) <= sizeof(record));
		free(header);
	}
}

static void
film(void)
{
	struct camera_film_clock c = { 0 };
	int w = 0, h = 0;

	CHECK(camera_film_size(1504, 1128, &w, &h) && w == 1280 && h == 720);
	CHECK(camera_film_size(1128, 1504, &w, &h) && w == 720 && h == 1280);
	CHECK(camera_film_size(1280, 720, &w, &h) && w == 1280 && h == 720);
	CHECK(!camera_film_size(1278, 720, &w, &h) && !camera_film_size(0, 1 << 30, &w, &h) && !camera_film_size(-1280, -7200, &w, &h));

	/* the pictures' clock is 100 s off; the encoder falls behind by 20 ms a picture */
	CHECK(!camera_film_leave_out(&c, 100.05, false, false));
	CHECK(!camera_film_leave_out(&c, 100.02, false, false));
	CHECK(!camera_film_leave_out(&c, 100.26, false, false));
	CHECK(camera_film_leave_out(&c, 100.28, false, false));
	CHECK(!camera_film_leave_out(&c, 100.28, true, false));         /* the recording's stop */
	CHECK(!camera_film_leave_out(&c, 100.28, false, true));         /* the chip encodes */
	CHECK(!camera_film_leave_out(&c, 100.10, false, false));        /* caught up */
	CHECK(!camera_film_leave_out(&c, 160.00, false, false));        /* the next film: another start, not a minute late */
	CHECK(camera_film_leave_out(&c, 160.30, false, false));
	CHECK(!camera_film_leave_out(&c, 3.00, false, false));
	CHECK(!camera_film_leave_out(&c, 3.20, false, false));
}

int
main(void)
{
	known_streams();
	random_streams();
	film();
	printf("h264_avcc_test: %lu checks hold\n", checks);
	return 0;
}
