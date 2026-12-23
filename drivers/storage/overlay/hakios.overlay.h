/* SPDX-License-Identifier: MIT-0 */
/*
 * A disk that is only read, with everything written to it kept in memory: the map from its blocks to the memory, as plain C
 * (tools/overlay-test.sh). hakios.overlay_dev.c is the block device made of it.
 *
 * The disk is counted in pieces of OVL_PIECE bytes. A piece never written is read from the disk below; the first write to one
 * takes memory for it, and a write of a part of it reads the rest from below first. Memory is taken in slabs, up to a limit;
 * at the limit a write to a new piece fails with OVL_FULL and changes nothing, while pieces that have memory take writes as before.
 * Nothing is ever given back, and nothing here can write to the disk below: there is no function for it.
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

enum { OVL_OK = 0, OVL_RANGE = -1, OVL_FULL = -2, OVL_BELOW = -3 };

struct overlay {
	uint64_t        size;           /* of the disk, bytes */
	uint32_t        pieces;
	uint32_t        *map;           /* per piece: 0, or 1 + the number of its memory */
	uint8_t         **slab;
	uint32_t        slabs, slabs_max;
	uint32_t        used;           /* pieces that have memory */
	uint64_t        refused;        /* writes that found the limit */
	/* the disk below: len bytes at offset; 0, or not */
	int             (*below)(void *ctx, uint64_t offset, uint8_t *to, uint64_t len);
	void            *ctx;
	uint8_t         *(*slab_new)(uint32_t bytes);   /* memory, any content; NULL when there is none */
};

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
	o->slabs = o->used = 0;
	o->slabs_max = slabs_max;
	o->refused = 0;
}

static inline uint8_t *
overlay_memory(const struct overlay *o, uint32_t piece)
{
	uint32_t n = o->map[piece];

	return n == 0 ? NULL : o->slab[(n - 1) / OVL_SLAB_PIECES] + (size_t)((n - 1) % OVL_SLAB_PIECES) * OVL_PIECE;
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

			if (o->used == o->slabs * OVL_SLAB_PIECES) {
				uint8_t *s = o->slabs < o->slabs_max ? o->slab_new(OVL_SLAB) : NULL;

				if (s == NULL) {
					o->refused++;
					return OVL_FULL;
				}
				o->slab[o->slabs++] = s;
			}
			m = o->slab[o->used / OVL_SLAB_PIECES] + (size_t)(o->used % OVL_SLAB_PIECES) * OVL_PIECE;
			if (n != whole && o->below(o->ctx, start, m, whole) != 0) {
				return OVL_BELOW;       /* the memory stays free for the next one */
			}
			o->map[piece] = ++o->used;
		}
		memcpy(m + in, from, (size_t)n);
		offset += n;
		from += n;
		len -= n;
	}
	return OVL_OK;
}

#endif /* _HAKIOS_OVERLAY_H_ */
