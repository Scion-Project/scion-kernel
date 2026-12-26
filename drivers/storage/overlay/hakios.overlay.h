/* SPDX-License-Identifier: MIT-0 */
/*
 * A disk that is only read, with everything written to it kept in memory: the map from its blocks to the memory, as plain C
 * (tools/overlay-test.sh). hakios.overlay_dev.c is the block device made of it.
 *
 * The disk is counted in pieces of OVL_PIECE bytes. A piece never written is read from the disk below; the first write to one
 * takes memory for it, and a write of a part of it reads the rest from below first. Memory is taken in slabs, up to a limit;
 * at the limit a write to a new piece fails with OVL_FULL and changes nothing, while pieces that have memory take writes as before.
 * What the file system says it no longer needs (overlay_unmap) frees the memory of a piece for the next one, once every quarter of
 * the piece was said to be free and none was written since: files are given and taken 4 KB at a time. Such a piece reads as the disk
 * below again. Slabs stay ours. Nothing here can write to the disk below: there is no function for it.
 */
#ifndef _HAKIOS_OVERLAY_H_
#define _HAKIOS_OVERLAY_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define OVL_PIECE               16384u          /* a page of iOS on this phone */
#define OVL_SLAB_PIECES         64u             /* 1 MiB of memory at a time */
#define OVL_SLAB                (OVL_PIECE * OVL_SLAB_PIECES)
#define OVL_QUARTER             (OVL_PIECE / 4)
#define OVL_NUMBER              0x0fffffffu     /* of a word of the map: 1 + the number of the piece's memory ... */
#define OVL_FREE_SHIFT          28              /* ... and a bit for each quarter that is free, in the file system's eyes */

enum { OVL_OK = 0, OVL_RANGE = -1, OVL_FULL = -2, OVL_BELOW = -3 };

struct overlay {
	uint64_t        size;           /* of the disk, bytes */
	uint32_t        pieces;
	uint32_t        *map;           /* per piece: 0, or OVL_NUMBER and the free quarters */
	uint8_t         **slab;
	uint32_t        slabs, slabs_max;
	uint32_t        used;           /* pieces that have memory */
	uint32_t        taken;          /* pieces of the slabs that were ever given out */
	uint32_t        spare;          /* 0, or 1 + the number of a piece's memory given back; its first word is the next one's */
	uint64_t        refused;        /* writes that found the limit */
	/* the disk below: len bytes at offset; 0, or not */
	int             (*below)(void *ctx, uint64_t offset, uint8_t *to, uint64_t len);
	void            *ctx;
	uint8_t         *(*slab_new)(uint32_t bytes);   /* memory, any content; NULL when there is none */
};

/*
 * How many bytes the file system may still put in new places. An eighth of the memory is kept from it: when its files get no more
 * room, its journal and catalogue still have some, and it is a full disk and not a broken one.
 */
static inline uint64_t
overlay_room(const struct overlay *o)
{
	uint64_t all = (uint64_t)o->slabs_max * OVL_SLAB_PIECES, may = all - all / 8;

	return o->used >= may ? 0 : (may - o->used) * OVL_PIECE;
}

/* the length of the two tables overlay_init() is given, zeroed; 0 when the numbers are no disk's */
static inline uint32_t
overlay_pieces(uint64_t size)
{
	uint64_t n = size / OVL_PIECE + (size % OVL_PIECE != 0);

	return n == 0 || n >= UINT32_MAX ? 0 : (uint32_t)n;
}

static inline void
overlay_init(struct overlay *o, uint64_t size, uint32_t *map, uint8_t **slab, uint32_t slabs_max)
{
	o->size = size;
	o->pieces = overlay_pieces(size);
	o->map = map;
	o->slab = slab;
	o->slabs = o->used = o->taken = o->spare = 0;
	o->slabs_max = slabs_max;
	o->refused = 0;
}

/* memory number n - 1; NULL for 0 */
static inline uint8_t *
overlay_numbered(const struct overlay *o, uint32_t n)
{
	return n == 0 ? NULL : o->slab[(n - 1) / OVL_SLAB_PIECES] + (size_t)((n - 1) % OVL_SLAB_PIECES) * OVL_PIECE;
}

static inline uint8_t *
overlay_memory(const struct overlay *o, uint32_t piece)
{
	return overlay_numbered(o, o->map[piece] & OVL_NUMBER);
}

/* the bits of the quarters from byte a to byte b of a piece (b not among them): all it touches, or only those it covers whole */
static inline uint32_t
overlay_quarters(uint32_t a, uint32_t b, bool whole)
{
	uint32_t first = whole ? (a + OVL_QUARTER - 1) / OVL_QUARTER : a / OVL_QUARTER;
	uint32_t end = whole ? b / OVL_QUARTER : (b + OVL_QUARTER - 1) / OVL_QUARTER;

	return first >= end ? 0 : ((1u << end) - (1u << first)) << OVL_FREE_SHIFT;
}

static inline bool
overlay_in_range(const struct overlay *o, uint64_t offset, uint64_t len)
{
	return offset <= o->size && len <= o->size - offset;
}

/* Readers may run side by side; none beside a writer. */
static inline int
overlay_read(const struct overlay *o, uint64_t offset, uint8_t *to, uint64_t len)
{
	if (!overlay_in_range(o, offset, len)) {
		return OVL_RANGE;
	}
	while (len != 0) {
		uint32_t piece = (uint32_t)(offset / OVL_PIECE), in = (uint32_t)(offset % OVL_PIECE);
		uint64_t n = OVL_PIECE - in;
		const uint8_t *m = overlay_memory(o, piece);

		if (m == NULL) {
			/* all that follows and is not in memory either, in one read of the disk */
			while (n < len && o->map[++piece] == 0) {
				n += OVL_PIECE;
			}
		}
		n = n < len ? n : len;
		if (m != NULL) {
			memcpy(to, m + in, (size_t)n);
		} else if (o->below(o->ctx, offset, to, n) != 0) {
			return OVL_BELOW;
		}
		offset += n;
		to += n;
		len -= n;
	}
	return OVL_OK;
}

/* One writer at a time. On an error the bytes before the piece that failed are written, those of it and after it are not. */
static inline int
overlay_write(struct overlay *o, uint64_t offset, const uint8_t *from, uint64_t len)
{
	if (!overlay_in_range(o, offset, len)) {
		return OVL_RANGE;
	}
	while (len != 0) {
		uint32_t piece = (uint32_t)(offset / OVL_PIECE), in = (uint32_t)(offset % OVL_PIECE);
		uint64_t n = OVL_PIECE - in, start = offset - in;
		uint8_t *m = overlay_memory(o, piece);

		n = n < len ? n : len;
		if (m == NULL) {
			uint64_t whole = o->size - start < OVL_PIECE ? o->size - start : OVL_PIECE;     /* the disk's last piece may be short */

			if (o->spare == 0 && o->taken == o->slabs * OVL_SLAB_PIECES) {
				uint8_t *s = o->slabs < o->slabs_max ? o->slab_new(OVL_SLAB) : NULL;

				if (s == NULL) {
					o->refused++;
					return OVL_FULL;
				}
				o->slab[o->slabs++] = s;
			}
			uint32_t number = o->spare != 0 ? o->spare : o->taken + 1, next = 0;

			m = overlay_numbered(o, number);
			if (o->spare != 0) {
				memcpy(&next, m, sizeof(next));
			}
			if (n != whole && o->below(o->ctx, start, m, whole) != 0) {
				if (o->spare != 0) {
					memcpy(m, &next, sizeof(next));
				}
				return OVL_BELOW;       /* the memory stays free for the next one */
			}
			if (o->spare != 0) {
				o->spare = next;
			} else {
				o->taken++;
			}
			o->map[piece] = number;
			o->used++;
		}
		o->map[piece] &= ~overlay_quarters(in, in + (uint32_t)n, false);
		memcpy(m + in, from, (size_t)n);
		offset += n;
		from += n;
		len -= n;
	}
	return OVL_OK;
}

/*
 * The file system no longer needs these bytes and will not read them before it has written them again. Like a writer: alone.
 * A quarter it does not cover whole stays as it is. Returns the pieces whose memory it freed.
 */
static inline uint32_t
overlay_unmap(struct overlay *o, uint64_t offset, uint64_t len)
{
	uint32_t freed = 0;

	if (!overlay_in_range(o, offset, len)) {
		return 0;
	}
	while (len != 0) {
		uint32_t piece = (uint32_t)(offset / OVL_PIECE), in = (uint32_t)(offset % OVL_PIECE);
		uint64_t n = OVL_PIECE - in;

		n = n < len ? n : len;
		if (o->map[piece] != 0) {
			o->map[piece] |= overlay_quarters(in, in + (uint32_t)n, true);
			if (o->map[piece] >> OVL_FREE_SHIFT == 0xf) {
				uint32_t number = o->map[piece] & OVL_NUMBER;

				memcpy(overlay_numbered(o, number), &o->spare, sizeof(o->spare));
				o->spare = number;
				o->map[piece] = 0;
				o->used--;
				freed++;
			}
		}
		offset += n;
		len -= n;
	}
	return freed;
}

#endif /* _HAKIOS_OVERLAY_H_ */
