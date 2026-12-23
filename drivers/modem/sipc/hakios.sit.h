/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.sit.h: the frames a Pixel's Samsung modem and the AP put into their byte queues (hakios.sipc_mem.h). The Galaxy S9's
 * have another head (hakios.sipc5.h). Plain C over bytes: no kernel; the caller has the state. Host test:
 * tools/modem/s5400-codec-test.sh.
 *
 *   +0  u16  0xABCD
 *   +2  u16  the frame's number, one count for everything the AP sends
 *   +4  u8   how many frames of this message still come after this one
 *   +5  u8   0xC0 a message in one frame; else the message's number (6 bits) with 0x80 on every frame but the last, 0x40 on the last
 *   +6  u16  the head and the data, without the padding
 *   +8  u8   the channel
 *   +9  u8   the frame's number in the channel
 *   +10 u16  0
 * and the data, padded to a multiple of 8. A frame has 2048 bytes at most, a longer message is cut into several.
 *
 * The other side writes the queue too: a head that is not one empties the queue, because nothing after it can be found again.
 *
 * The facts are from Google's published GPL kernel modules for the phone (radio/samsung/s5400), read as data; nothing copied.
 */
#ifndef HAKIOS_SIT_H
#define HAKIOS_SIT_H

#include <string.h>
#include "hakios.sipc_mem.h"

#define SIT_MARK                0xABCDu
#define SIT_HEAD                12u
#define SIT_FRAME               2048u
#define SIT_DATA                (SIT_FRAME - SIT_HEAD)
#define SIT_PAD(n)              (((n) + 7u) & ~7u)
#define SIT_FRAME_MOST          SIT_PAD(0xffffu)        /* what a head can say, padded: a reader's buffer */
#define SIT_ONE                 0xC0u
#define SIT_MORE                0x80u
#define SIT_LAST                0x40u
#define SIT_MESSAGE             0x3Fu

struct sit_tx {
	uint16_t frame;
	uint8_t message;
	uint8_t in_channel[256];
};

struct sit_head {
	uint8_t left, part, channel;
	uint32_t length;                        /* of the data */
};

static inline void
sit_put16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

/* how much of a queue a message of n bytes takes */
static inline uint32_t
sit_room(uint32_t n)
{
	uint32_t whole = n / SIT_DATA, rest = n % SIT_DATA;

	return whole * SIT_FRAME + (rest != 0 || whole == 0 ? SIT_PAD(SIT_HEAD + rest) : 0);
}

/*
 * One message into the queue, all of its frames or none: false, with nothing written, if there is no room (the reader may make
 * some), or for a message no count of frames can say. `whole`: one frame however long (the boot channel's messages are never
 * cut); scratch is then SIT_FRAME_MOST bytes, else SIT_FRAME.
 */
static inline bool
sit_send(struct sit_tx *tx, const struct sipc_q *q, uint8_t channel, const uint8_t *data, uint32_t n, bool whole, uint8_t *scratch,
    void (*sync)(void))
{
	uint32_t head, tail, frames = whole || n == 0 ? 1 : (n + SIT_DATA - 1) / SIT_DATA;

	if (frames > 256 || (whole && n > 0xffffu - SIT_HEAD) || !sipc_q_words(q, &head, &tail) ||
	    (whole ? SIT_PAD(SIT_HEAD + n) : sit_room(n)) >= q->size - sipc_q_used(q, head, tail)) {
		return false;
	}
	if (frames > 1) {
		tx->message = (tx->message + 1) & SIT_MESSAGE;
	}
	for (uint32_t i = 0; i < frames; i++) {
		uint32_t part = i + 1 < frames ? SIT_DATA : n - i * SIT_DATA, size = SIT_PAD(SIT_HEAD + part);

		memset(scratch, 0, SIT_HEAD);
		sit_put16(scratch, SIT_MARK);
		sit_put16(scratch + 2, ++tx->frame);
		scratch[4] = (uint8_t)(frames - 1 - i);
		scratch[5] = (uint8_t)(frames == 1 ? SIT_ONE : (i + 1 < frames ? SIT_MORE : SIT_LAST) | tx->message);
		sit_put16(scratch + 6, SIT_HEAD + part);
		scratch[8] = channel;
		scratch[9] = ++tx->in_channel[channel];
		if (part != 0) {
			memcpy(scratch + SIT_HEAD, data + i * SIT_DATA, part);
		}
		memset(scratch + SIT_HEAD + part, 0, size - SIT_HEAD - part);
		if (!sipc_q_put(q, scratch, size, sync)) {
			return false;                   /* (the room was there: the words changed under us) */
		}
	}
	return true;
}

enum sit_got { SIT_NOTHING, SIT_FRAME_READ, SIT_LOST };

/* the next frame, its data behind its head in `frame` (SIT_FRAME_MOST bytes). SIT_LOST: the queue made no sense and is emptied */
static inline enum sit_got
sit_take(const struct sipc_q *q, uint8_t *frame, struct sit_head *h)
{
	uint32_t head, tail, have, length;

	if (!sipc_q_words(q, &head, &tail)) {
		return SIT_LOST;                        /* (nothing here to put right: the words are the modem's) */
	}
	if (head == tail) {
		return SIT_NOTHING;
	}
	have = sipc_q_peek(q, frame, SIT_HEAD);
	length = (uint32_t)frame[6] | (uint32_t)frame[7] << 8;
	if (have == 0 || frame[0] != (SIT_MARK & 0xff) || frame[1] != SIT_MARK >> 8 || length < SIT_HEAD || SIT_PAD(length) > have) {
		sipc_mem_wr32(q->mem, q->tail, head);
		return SIT_LOST;
	}
	if (sipc_q_get(q, frame, SIT_PAD(length), false) == 0) {
		return SIT_LOST;
	}
	*h = (struct sit_head){ .left = frame[4], .part = frame[5], .channel = frame[8], .length = length - SIT_HEAD };
	return SIT_FRAME_READ;
}

/* one channel's message put together again */
struct sit_join {
	uint8_t *data;                          /* the caller's, `most` bytes */
	uint32_t most, length;
	uint8_t message;
	bool open;
	bool skip;                              /* the rest of `message` is not wanted: its beginning was dropped */
	uint32_t broken;                        /* messages dropped: too long, or their frames did not belong together */
};

/* a frame added; true: `data` has a whole message of `length` bytes, until the next call */
static inline bool
sit_joined(struct sit_join *j, const struct sit_head *h, const uint8_t *data)
{
	uint8_t kind = h->part & SIT_ONE, message = h->part & SIT_MESSAGE;

	if ((j->open || j->skip) && (kind == SIT_ONE || message != j->message)) {
		j->broken += j->open;
		j->open = j->skip = false;
	}
	if (j->skip || kind == 0) {
		j->skip = j->skip && kind != SIT_LAST;
		return false;
	}
	if (!j->open) {
		j->length = 0;
		j->message = message;
	}
	if (h->length > j->most - j->length) {
		j->broken++;
		j->open = false;
		j->skip = kind == SIT_MORE;
		return false;
	}
	memcpy(j->data + j->length, data, h->length);
	j->length += h->length;
	j->open = kind == SIT_MORE;
	return !j->open;
}

#endif /* HAKIOS_SIT_H */
