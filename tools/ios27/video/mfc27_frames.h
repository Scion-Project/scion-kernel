/* SPDX-License-Identifier: MIT-0 */
/*
 * The pictures the decoder library (mfc27.c) gives to VideoToolbox: a copy of the block's frame, and how long it stays
 * held. Plain C, no framework: tools/mfc-frames-test.sh checks it on a host.
 *
 * Why a copy. The block writes only to memory below 4 GB, of which there are 16 pieces. The display server keeps some
 * of the surfaces it was given after their film is gone, so pieces given out did not come back (docs/ios27/VIDEO.md, "A
 * film in a player"). The block's frames therefore stay in this process, and what goes out is an ordinary surface.
 *
 * Why held. Nothing in this process says that a client still uses a surface. One released too early goes round in the
 * pool and is written again before it was shown: a picture from the future, then the right ones, then that one again
 * (YouTube's short films, one picture in three, with 6 held). Both found, and 20 tested, by danstronics on a Galaxy S9+
 * (docs/star2lte-absorb.md).
 */
#ifndef MFC27_FRAMES_H
#define MFC27_FRAMES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define MFC27_HELD_MOST         20u             /* pictures held after they were given out */
#define MFC27_HELD_LEAST        6u              /* ... however large they are */
#define MFC27_HELD_BYTES        (64u << 20)     /* ... and not more memory than this: 20 of 1920x1088 */

/* how many pictures of a size (4:2:0, 8 bits) stay held */
static inline unsigned
mfc27_held_count(uint32_t width, uint32_t height)
{
	const uint64_t bytes = (uint64_t)width * height * 3 / 2;
	const uint64_t fit = bytes != 0 ? MFC27_HELD_BYTES / bytes : MFC27_HELD_MOST;

	return fit > MFC27_HELD_MOST ? MFC27_HELD_MOST : fit < MFC27_HELD_LEAST ? MFC27_HELD_LEAST : (unsigned)fit;
}

struct mfc27_held {
	void *frame[MFC27_HELD_MOST];
	unsigned at, count;             /* count: how many stay held (0: not set, nothing is) */
};

/* `frame` is held from here; what comes back is the one held longest, for the caller to release (NULL: none yet) */
static inline void *
mfc27_hold(struct mfc27_held *h, void *frame)
{
	void *oldest;

	if (h->count == 0 || h->count > MFC27_HELD_MOST) {
		return frame;
	}
	oldest = h->frame[h->at];
	h->frame[h->at] = frame;
	h->at = (h->at + 1) % h->count;
	return oldest;
}

/* one plane of a picture as it lies in memory */
struct mfc27_plane {
	uint8_t *base;
	size_t row;                     /* bytes from a row to the next */
	size_t width, height;           /* samples; a sample of the second plane is a pair of bytes */
};

/* a picture of two planes (NV12) copied: false, with nothing written, when the two are not of one shape */
static inline bool
mfc27_copy(const struct mfc27_plane to[2], const struct mfc27_plane from[2])
{
	for (unsigned i = 0; i < 2; i++) {
		const size_t bytes = from[i].width * (i + 1);

		if (to[i].base == NULL || from[i].base == NULL || from[i].width == 0 || from[i].height == 0 ||
		    to[i].width != from[i].width || to[i].height != from[i].height || bytes > to[i].row || bytes > from[i].row) {
			return false;
		}
	}
	for (unsigned i = 0; i < 2; i++) {
		const size_t bytes = from[i].width * (i + 1);

		if (to[i].row == bytes && from[i].row == bytes) {
			memcpy(to[i].base, from[i].base, bytes * from[i].height);
			continue;
		}
		for (size_t y = 0; y < from[i].height; y++) {
			memcpy(to[i].base + y * to[i].row, from[i].base + y * from[i].row, bytes);
		}
	}
	return true;
}

#endif
