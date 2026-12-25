// SPDX-License-Identifier: MIT-0
/*
 * tools/ios27/camera/h264_avcc.h: an H.264 stream with start codes (what the Exynos video block writes) as VideoToolbox wants
 * it: each NAL unit behind its length, and the parameter sets in an 'avcC' record (ISO/IEC 14496-15). Every write is held to
 * the room given. Plain C, so it is tested on the host (h264_avcc_test.c). From danstronics' tree
 * (https://github.com/danstronics/ios27-s9plus-exynos, 25 December 2026, inside its camera_encode.c).
 */
#ifndef SCION_H264_AVCC_H
#define SCION_H264_AVCC_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum { H264_NAL_SPS = 7, H264_NAL_PPS = 8, H264_NAL_DELIMITER = 9, H264_NAL_FILLER = 12 };

/* where the next start code (00 00 01) at or after `at` begins; `bytes` when there is none */
static inline uint32_t
h264_start_code(const uint8_t *s, uint32_t bytes, uint32_t at)
{
	while (bytes >= 3 && at <= bytes - 3) {
		const uint8_t *one = memchr(s + at + 2, 1, bytes - at - 2);

		if (one == NULL) {
			break;
		}
		at = (uint32_t)(one - s) - 2;
		if (s[at] == 0 && s[at + 1] == 0) {
			return at;
		}
		at++;
	}
	return bytes;
}

/* the NAL unit after the start code at or after *at, without the zeros behind it; *at moves past it. false: no more */
static inline bool
h264_next_nal(const uint8_t *s, uint32_t bytes, uint32_t *at, uint32_t *from, uint32_t *size)
{
	uint32_t code = h264_start_code(s, bytes, *at), end;

	if (code == bytes) {
		return false;
	}
	*from = code + 3;
	*at = end = h264_start_code(s, bytes, *from);
	while (end > *from && s[end - 1] == 0) {
		end--;
	}
	*size = end - *from;
	return true;
}

/* a picture's NAL units behind 4-byte lengths, without parameter sets, delimiters and filler; 0: none, or no room for all */
static inline uint32_t
h264_with_lengths(const uint8_t *in, uint32_t bytes, uint8_t *out, uint32_t room)
{
	uint32_t at = 0, from, size, n = 0;

	while (h264_next_nal(in, bytes, &at, &from, &size)) {
		const uint32_t kind = size != 0 ? in[from] & 31 : 0;

		if (kind == 0 || kind == H264_NAL_SPS || kind == H264_NAL_PPS || kind == H264_NAL_DELIMITER || kind == H264_NAL_FILLER) {
			continue;
		}
		if (room - n < 4 || size > room - n - 4) {
			return 0;
		}
		out[n++] = (uint8_t)(size >> 24);
		out[n++] = (uint8_t)(size >> 16);
		out[n++] = (uint8_t)(size >> 8);
		out[n++] = (uint8_t)size;
		memcpy(out + n, in + from, size);
		n += size;
	}
	return n;
}

static inline uint32_t
h264_avcc_set(uint8_t *out, uint32_t n, const uint8_t *set, uint32_t size)
{
	out[n++] = (uint8_t)(size >> 8);
	out[n++] = (uint8_t)size;
	memcpy(out + n, set, size);
	return n + size;
}

/* the 'avcC' record of a header with one sequence and one picture parameter set, 4:2:0 at 8 bits; 0: not such a header */
static inline uint32_t
h264_avcc(const uint8_t *header, uint32_t bytes, uint8_t *out, uint32_t room)
{
	uint32_t at = 0, from, size, sps = 0, sps_n = 0, pps = 0, pps_n = 0, n = 0;

	while (h264_next_nal(header, bytes, &at, &from, &size)) {
		if (size != 0 && (header[from] & 31) == H264_NAL_SPS) {
			sps = from, sps_n = size;
		} else if (size != 0 && (header[from] & 31) == H264_NAL_PPS) {
			pps = from, pps_n = size;
		}
	}
	if (sps_n < 4 || pps_n == 0 || sps_n > 0xffff || pps_n > 0xffff || room < 15 || sps_n + pps_n > room - 15) {
		return 0;
	}
	out[n++] = 1;                                   /* the record's version */
	memcpy(out + n, header + sps + 1, 3);           /* profile, constraints, level */
	n += 3;
	out[n++] = 0xff;                                /* lengths of 4 bytes */
	out[n++] = 0xe1;                                /* one sequence parameter set */
	n = h264_avcc_set(out, n, header + sps, sps_n);
	out[n++] = 1;                                   /* one picture parameter set */
	n = h264_avcc_set(out, n, header + pps, pps_n);
	if (header[sps + 1] == 100) {                   /* high: 4:2:0, 8 bits of each, no extensions */
		static const uint8_t high[4] = { 0xfd, 0xf8, 0xf8, 0 };

		memcpy(out + n, high, sizeof(high));
		n += sizeof(high);
	}
	return n;
}

#endif
