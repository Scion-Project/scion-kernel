/* SPDX-License-Identifier: MIT-0 */
/*
 * The messages by which the Pixel 10's main CPU and its always-on core (the AoC) agree on who drives the touch screen's
 * bus. They go over the service "com.google.tbn_service" of the AoC's firmware (hakios.lga_touch_bus.c). Plain C with no
 * kernel headers; tools/lga_touch_test.c plays the other side.
 *
 *   to the AoC     id, what is asked: 8 bytes. The bus is asked for with 2 (and given away with 1, which this kernel
 *                  never does)
 *   from it        id, error, what was asked, and a byte more: 13 bytes. Error 0 is yes; the id is the question's
 *   ... unasked    the same first three words with another operation: 3 is "I was reset", after which who has the bus
 *                  is to be settled again. The others are gestures with the screen off, which nobody here uses
 * Every word is 32 bits, the low byte first, nothing between the fields.
 *
 * Sources, read for the facts, no code taken: Google's touch bus negotiator (GPL-2.0; both versions send the same eight
 * bytes for this); the phone's stock device tree says it is messages and not a pad ("tbn,mode" is 2). Not run on a phone.
 */
#ifndef _HAKIOS_TBN_MSG_H_
#define _HAKIOS_TBN_MSG_H_

#include <stdint.h>

#define TBN_SERVICE             "com.google.tbn_service"
#define TBN_ASK_BYTES           8u
#define TBN_ANSWER_BYTES        13u
#define TBN_MESSAGE_MAX         64u             /* the longest it sends */
#define TBN_OP_ASK_FOR_BUS      2u
#define TBN_OP_WAS_RESET        3u

enum tbn_said { TBN_OTHER, TBN_WAS_RESET, TBN_YES, TBN_NO };

static inline void
tbn_put32(uint8_t *to, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++) {
		to[i] = (uint8_t)(v >> (8 * i));
	}
}

static inline uint32_t
tbn_get32(const uint8_t *from)
{
	return from[0] | (uint32_t)from[1] << 8 | (uint32_t)from[2] << 16 | (uint32_t)from[3] << 24;
}

static inline void
tbn_ask_for_bus(uint8_t out[TBN_ASK_BYTES], uint32_t id)
{
	tbn_put32(out, id);
	tbn_put32(out + 4, TBN_OP_ASK_FOR_BUS);
}

/* what a message of n bytes says to the one who asked for the bus with `id`; *error is set with TBN_NO */
static inline enum tbn_said
tbn_said(const uint8_t *in, uint32_t n, uint32_t id, int32_t *error)
{
	uint32_t operation = n >= 12 ? tbn_get32(in + 8) : 0;

	if (operation == TBN_OP_WAS_RESET) {
		return TBN_WAS_RESET;
	}
	if (operation != TBN_OP_ASK_FOR_BUS || n != TBN_ANSWER_BYTES || tbn_get32(in) != id) {
		return TBN_OTHER;               /* a gesture, or the answer to a question that was given up */
	}
	*error = (int32_t)tbn_get32(in + 4);
	return *error == 0 ? TBN_YES : TBN_NO;
}

#endif /* _HAKIOS_TBN_MSG_H_ */
