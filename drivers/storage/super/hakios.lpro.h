// SPDX-License-Identifier: MIT-0
/*
 * Where a logical partition of Android's (vendor_a, vendor_b) lies inside the phone's one "super" partition: a read-only
 * reader of the tables Android's liblp keeps at its start. Nothing is ever written. The caller reads super and makes the
 * SHA-256 sums; every count and offset in the tables is checked before it is used, and tables whose sum is wrong are not
 * looked at (the second copy is then).
 *
 * The layout, as tools/ufs-super.py has it: 4 KB left alone; the geometry, twice (4 KB each); then, for each slot, the
 * metadata, as large as the geometry says; then all of those once more. A metadata is a header (its own sum at 12, the
 * tables' at 48) and its tables: partitions (a name of 36 bytes, attributes, first extent, how many), extents (sectors, kind,
 * first sector, device). Slot 0's tables are what _a boots with, slot 1's _b.
 *
 * Plain C, no kernel headers: tools/android-super-test.sh runs it on a computer against tables made there.
 */
#ifndef _HAKIOS_LPRO_H_
#define _HAKIOS_LPRO_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LPRO_SECTOR             512u
#define LPRO_GEOMETRY_AT        4096u
#define LPRO_GEOMETRY_SIZE      4096u
#define LPRO_GEOMETRY_MAGIC     0x616c4467u
#define LPRO_HEADER_MAGIC       0x414c5030u
#define LPRO_HEADER_MOST        256u
#define LPRO_METADATA_MOST      (256u << 10)
#define LPRO_EXTENTS            16              /* of one partition */
#define LPRO_LINEAR             0u
#define LPRO_ZERO               1u

struct lpro_extent {
	uint64_t at, bytes;                     /* where in super, and how long; at is not meant when zero is set */
	bool zero;
};

struct lpro_partition {
	unsigned extents;
	uint64_t bytes;
	struct lpro_extent extent[LPRO_EXTENTS];
};

/* how super is read: `length` bytes at byte `at`: 0, or an errno; and the sum of `length` bytes */
struct lpro {
	int (*read)(void *ctx, uint64_t at, void *dst, uint32_t length);
	void (*sha256)(const void *data, size_t length, uint8_t sum[32]);
	void *ctx;
	uint8_t *scratch;                       /* LPRO_METADATA_MOST bytes of the caller's */
};

static inline uint16_t
lpro_le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

static inline uint32_t
lpro_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline uint64_t
lpro_le64(const uint8_t *p)
{
	return lpro_le32(p) | (uint64_t)lpro_le32(p + 4) << 32;
}

static inline bool
lpro_same(const uint8_t *a, const uint8_t *b, size_t n)
{
	uint8_t differ = 0;

	for (size_t i = 0; i < n; i++) {
		differ |= a[i] ^ b[i];
	}
	return differ == 0;
}

/* a sum kept inside what it is of: made with its own 32 bytes zero */
static inline bool
lpro_own_sum(const struct lpro *lp, uint8_t *data, size_t length, size_t at)
{
	uint8_t kept[32], sum[32];

	for (unsigned i = 0; i < 32; i++) {
		kept[i] = data[at + i];
		data[at + i] = 0;
	}
	lp->sha256(data, length, sum);
	for (unsigned i = 0; i < 32; i++) {
		data[at + i] = kept[i];
	}
	return lpro_same(kept, sum, 32);
}

/* one of the two geometries: how large a slot's metadata may be, and how many slots there are */
static inline bool
lpro_geometry(const struct lpro *lp, unsigned copy, uint32_t *metadata_most, uint32_t *slots)
{
	uint8_t *g = lp->scratch;
	uint32_t size;

	if (lp->read(lp->ctx, LPRO_GEOMETRY_AT + (uint64_t)copy * LPRO_GEOMETRY_SIZE, g, LPRO_GEOMETRY_SIZE) != 0 ||
	    lpro_le32(g) != LPRO_GEOMETRY_MAGIC) {
		return false;
	}
	size = lpro_le32(g + 4);
	if (size < 52 || size > LPRO_GEOMETRY_SIZE || !lpro_own_sum(lp, g, size, 8)) {
		return false;
	}
	*metadata_most = lpro_le32(g + 40);
	*slots = lpro_le32(g + 44);
	return *metadata_most >= LPRO_HEADER_MOST && *metadata_most <= LPRO_METADATA_MOST && *metadata_most % LPRO_SECTOR == 0 &&
	       *slots >= 1 && *slots <= 8;
}

/* a partition's name of 36 bytes, padded with zeroes */
static inline bool
lpro_named(const uint8_t *entry, const char *name)
{
	for (unsigned i = 0; i < 36; i++) {
		if (entry[i] != (uint8_t)name[i]) {
			return false;
		}
		if (name[i] == 0) {
			return true;
		}
	}
	return name[36] == 0;
}

/* one table of the metadata: `size` bytes an entry at least; where, how many, how far apart */
static inline bool
lpro_table(const uint8_t *header, const uint8_t *tables, uint32_t tables_size, unsigned nr, uint32_t size, const uint8_t **first,
    uint32_t *count, uint32_t *step)
{
	const uint8_t *d = header + 80 + 12 * nr;
	uint32_t at = lpro_le32(d);

	*count = lpro_le32(d + 4);
	*step = lpro_le32(d + 8);
	if (*step < size || *step > 4096 || at > tables_size || *count > (tables_size - at) / *step) {
		return false;
	}
	*first = tables + at;
	return true;
}

/*
 * The partition of this name by this slot's tables: 0 with where it lies; ENOENT when these tables have none, or an empty one;
 * EINVAL when there are no tables here that hold together; or why super could not be read. `size` is super's.
 */
static inline int
lpro_find(const struct lpro *lp, uint64_t size, unsigned slot, const char *name, struct lpro_partition *out)
{
	uint32_t most = 0, slots = 0;
	enum { NOT_THERE = 2 /* ENOENT */, NOT_TABLES = 22 /* EINVAL */ };

	if (!lpro_geometry(lp, 0, &most, &slots) && !lpro_geometry(lp, 1, &most, &slots)) {
		return NOT_TABLES;
	}
	if (slot >= slots) {
		return NOT_THERE;
	}
	for (unsigned copy = 0; copy < 2; copy++) {
		uint8_t *h = lp->scratch, sum[32];
		const uint8_t *partitions, *extents, *p = NULL;
		uint32_t header_size, tables_size, count, step, extent_count, extent_step, first, n;
		uint64_t at = LPRO_GEOMETRY_AT + 2 * LPRO_GEOMETRY_SIZE + (uint64_t)most * (slot + copy * slots);

		if (lp->read(lp->ctx, at, h, most) != 0 || lpro_le32(h) != LPRO_HEADER_MAGIC || lpro_le16(h + 4) != 10) {
			continue;
		}
		header_size = lpro_le32(h + 8);
		tables_size = lpro_le32(h + 44);
		if (header_size < 128 || header_size > LPRO_HEADER_MOST || tables_size > most - header_size ||
		    !lpro_own_sum(lp, h, header_size, 12)) {
			continue;
		}
		lp->sha256(h + header_size, tables_size, sum);
		if (!lpro_same(sum, h + 48, 32) ||
		    !lpro_table(h, h + header_size, tables_size, 0, 52, &partitions, &count, &step) ||
		    !lpro_table(h, h + header_size, tables_size, 1, 24, &extents, &extent_count, &extent_step)) {
			continue;
		}
		for (uint32_t i = 0; i < count && p == NULL; i++) {
			p = lpro_named(partitions + (size_t)i * step, name) ? partitions + (size_t)i * step : NULL;
		}
		if (p == NULL || (n = lpro_le32(p + 44)) == 0) {
			return NOT_THERE;
		}
		first = lpro_le32(p + 40);
		if (n > LPRO_EXTENTS || first > extent_count || n > extent_count - first) {
			return NOT_TABLES;
		}
		out->extents = n;
		out->bytes = 0;
		for (uint32_t i = 0; i < n; i++) {
			const uint8_t *e = extents + (size_t)(first + i) * extent_step;
			uint64_t sectors = lpro_le64(e), sector = lpro_le64(e + 12);
			uint32_t kind = lpro_le32(e + 8), device = lpro_le32(e + 20);

			if (sectors == 0 || sectors > size / LPRO_SECTOR || (kind != LPRO_LINEAR && kind != LPRO_ZERO) ||
			    (kind == LPRO_LINEAR && (device != 0 || sector > size / LPRO_SECTOR - sectors))) {
				return NOT_TABLES;
			}
			out->extent[i].zero = kind == LPRO_ZERO;
			out->extent[i].at = out->extent[i].zero ? 0 : sector * LPRO_SECTOR;
			out->extent[i].bytes = sectors * LPRO_SECTOR;
			out->bytes += sectors * LPRO_SECTOR;
		}
		return 0;
	}
	return NOT_TABLES;
}

/* `length` bytes at byte `at` of the partition, from wherever in super they lie: 0, or an errno */
static inline int
lpro_read(const struct lpro *lp, const struct lpro_partition *p, uint64_t at, void *dst, uint32_t length)
{
	uint8_t *to = dst;

	if (at > p->bytes || length > p->bytes - at) {
		return 22 /* EINVAL */;
	}
	for (unsigned i = 0; i < p->extents && length != 0; i++) {
		const struct lpro_extent *e = &p->extent[i];
		uint32_t n;

		if (at >= e->bytes) {
			at -= e->bytes;
			continue;
		}
		n = length < e->bytes - at ? length : (uint32_t)(e->bytes - at);
		if (e->zero) {
			for (uint32_t b = 0; b < n; b++) {
				to[b] = 0;
			}
		} else {
			int error = lp->read(lp->ctx, e->at + at, to, n);

			if (error != 0) {
				return error;
			}
		}
		to += n;
		length -= n;
		at = 0;
	}
	return 0;
}

#endif /* _HAKIOS_LPRO_H_ */
