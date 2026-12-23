/* SPDX-License-Identifier: MIT-0 */
/*
 * The one other thing this kernel asks of the Tensor G5's security processor: to check the signature of the always-on
 * core's (the AoC's) firmware and take the memory it lies in, as Google's driver asks it. Plain C with no kernel headers
 * (tools/lga-gsa-test.sh).
 *
 * The keys' gate (hakios.gsa_msg.h) stays as narrow as it was; this message has a gate of its own, which lets through two
 * commands and one place in memory: the AoC's own 48 MB. The security processor alone decides whether the image is good.
 * It is Google's, unmodified, and this side has nothing to say about it but where it is.
 *
 *   90            header address (low, high), body address (low, high): an image with a 4096-byte header
 *   0x1a7d0010    the same, then the body's length and the header's: one with the 20480-byte post-quantum header
 *   the answer    the command with bit 31 set, an error (0 none), no values
 *
 * Sources, read for the facts, no code taken: gsa_core.c, gsa_mbox.h, gsa_mbox.c (GPL-2.0, as hakios.gsa_msg.h says). A
 * Pixel 10 Pro's GSA took 90 from a kernel like this one (the MIT-licensed port of iOS to that phone, its notes).
 */
#ifndef _HAKIOS_GSA_AOC_H_
#define _HAKIOS_GSA_AOC_H_

#include "hakios.gsa_msg.h"

#define GSA_CMD_AOC_LOAD        90u
#define GSA_CMD_AOC_LOAD_PQ     0x1a7d0010u

#define GSA_AOC_MEMORY          0x8d200000ull
#define GSA_AOC_MEMORY_SIZE     0x03000000u
#define GSA_AOC_HEADER          0x1000u
#define GSA_AOC_HEADER_PQ       0x5000u

/* an image in the AoC's memory: its body at the start, its header `header_at` behind that */
struct gsa_aoc {
	uint32_t header_at, header_size, body_size;
	uint32_t room;                          /* where the memory begins that the firmware shares with this kernel */
};

static inline const char *
gsa_aoc_error(const struct gsa_aoc *a)
{
	if (a->header_size != GSA_AOC_HEADER && a->header_size != GSA_AOC_HEADER_PQ) {
		return "a header of a length the security processor does not take";
	}
	if (a->header_at % 0x1000 != 0 || a->room > GSA_AOC_MEMORY_SIZE || a->header_at > a->room ||
	    a->header_size > a->room - a->header_at || a->body_size == 0 || a->body_size > a->header_at) {
		return "an image that is not inside the always-on core's memory";
	}
	return NULL;
}

static inline void
gsa_aoc_message(uint32_t m[GSA_MSG_WORDS], const struct gsa_aoc *a)
{
	bool pq = a->header_size == GSA_AOC_HEADER_PQ;
	uint64_t header = GSA_AOC_MEMORY + a->header_at;

	for (int i = 0; i < GSA_MSG_WORDS; i++) {
		m[i] = 0;
	}
	m[0] = pq ? GSA_CMD_AOC_LOAD_PQ : GSA_CMD_AOC_LOAD;
	m[1] = pq ? 6 : 4;
	m[2] = (uint32_t)header;
	m[3] = (uint32_t)(header >> 32);
	m[4] = (uint32_t)GSA_AOC_MEMORY;
	m[5] = (uint32_t)(GSA_AOC_MEMORY >> 32);
	if (pq) {
		m[6] = a->body_size;
		m[7] = a->header_size;
	}
}

static inline const char *
gsa_aoc_answer_error(const uint32_t answer[GSA_MSG_WORDS], const struct gsa_aoc *a)
{
	uint32_t command = a->header_size == GSA_AOC_HEADER_PQ ? GSA_CMD_AOC_LOAD_PQ : GSA_CMD_AOC_LOAD;

	if (answer[GSA_A_CMD] != (command | GSA_ANSWER)) {
		return "an answer to something else";
	}
	return gsa_error_name(answer[GSA_A_ERROR]);
}

#endif /* _HAKIOS_GSA_AOC_H_ */
