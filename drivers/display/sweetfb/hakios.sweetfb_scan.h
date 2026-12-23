/* SPDX-License-Identifier: MIT-0 */
/*
 * Two questions of the display service (the fork's SweetFramebuffer.cpp) on a phone whose panel is drawn by a copy of each
 * frame, apart from the kernel so that a host test can hold them (tools/sweetfb_scan_test.c, tools/sweetfb-scan-test.sh).
 * Plain C, no kernel header (a codec: tools/arch-layers.conf).
 *
 *   sfs_whole()     is a swap one surface, as large as the display, drawn as it is? Then the display controller can read
 *                   the surface itself (hakios_disp_scan(), hakios.disp_core.h), or at least the frame owes nothing to
 *                   what was shown before. The record is one of hakios.sweetfb_rec.h's shape.
 *   sfs_row_copy()  for a frame that has to be copied: a row that the buffer already holds is not written again. iOS 27's
 *                   record says somewhere what changed since the last swap, but where is not known, so it is found out:
 *                   each row's 64-bit hash is kept, per buffer. This saves writes to memory and frames that need not be
 *                   sent, not the processor's time: on the one computer it was timed on (an M1, cached memory) a row's hash
 *                   took two to three times as long as its copy (docs/pixel10-scanout.md). So: off by default.
 */
#ifndef HAKIOS_SWEETFB_SCAN_H
#define HAKIOS_SWEETFB_SCAN_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define SFS_LAYERS              4u
#define SFS_ROWS_MAX            4096u

/* the surface's number, or 0: more than one layer, or one that is scaled, moved or smaller than the display */
static inline uint32_t
sfs_whole(const uint8_t *rec, uint32_t width, uint32_t height)
{
	uint32_t first, second, mask, id = 0, found = 0;
	int32_t from[4], to[4];

	/* (0x48 further on in records that have their swap's number there) */
	memcpy(&first, rec + 0x50, sizeof(first));
	memcpy(&second, rec + 0x98, sizeof(second));
	rec += second != 0 && first == 0 ? 0x48 : 0;
	memcpy(&mask, rec + 0x104, sizeof(mask));
	for (uint32_t i = 0; i < SFS_LAYERS; i++) {
		uint32_t n;

		memcpy(&n, rec + 0x54 + 4 * i, sizeof(n));
		if ((mask & (1u << i)) == 0 || n == 0) {
			continue;
		}
		if (++found > 1) {
			return 0;
		}
		memcpy(from, rec + 0x64 + 16 * i, sizeof(from));
		memcpy(to, rec + 0xc4 + 16 * i, sizeof(to));
		id = n;
	}
	if (found == 0 || from[0] != 0 || from[1] != 0 || to[0] != 0 || to[1] != 0 || to[2] != (int32_t)width ||
	    to[3] != (int32_t)height || from[2] != to[2] || from[3] != to[3]) {
		return 0;
	}
	return id;
}

/* what a buffer holds, row by row; 0: not known. A row's hash is never 0 */
struct sfs_rows {
	uint64_t hash[SFS_ROWS_MAX];
};

static inline uint64_t
sfs_mix(uint64_t x)
{
	x ^= x >> 32;
	x *= 0xd6e8feb86659fd93ull;
	x ^= x >> 32;
	x *= 0xd6e8feb86659fd93ull;
	return x ^ (x >> 32);
}

/* of `bytes`, a multiple of 4. Every step can be undone, so two rows that differ in one word never have the same */
static inline uint64_t
sfs_hash(const void *row, uint32_t bytes)
{
	const uint8_t *p = (const uint8_t *)row;
	uint64_t h[4] = { 0x243f6a8885a308d3ull, 0x13198a2e03707344ull, 0xa4093822299f31d0ull, 0x082efa98ec4e6c89ull }, w[4], all;

	for (; bytes >= sizeof(w); bytes -= sizeof(w), p += sizeof(w)) {
		memcpy(w, p, sizeof(w));
		for (uint32_t i = 0; i < 4; i++) {
			h[i] = (h[i] ^ w[i]) * 0x9e3779b97f4a7c15ull;
			h[i] ^= h[i] >> 29;
		}
	}
	for (; bytes >= 4; bytes -= 4, p += 4) {
		uint32_t one;

		memcpy(&one, p, sizeof(one));
		h[0] = (h[0] ^ one) * 0x9e3779b97f4a7c15ull;
		h[0] ^= h[0] >> 29;
	}
	all = sfs_mix(h[0]);
	all = sfs_mix(all ^ h[1]);
	all = sfs_mix(all ^ h[2]);
	all = sfs_mix(all ^ h[3]);
	return all != 0 ? all : 1;
}

/* a whole row, into the buffer that `held` is about. True: it was written */
static inline bool
sfs_row_copy(struct sfs_rows *held, uint32_t row, void *to, const void *from, uint32_t bytes)
{
	uint64_t hash;

	if (row >= SFS_ROWS_MAX) {
		memcpy(to, from, bytes);
		return true;
	}
	hash = sfs_hash(from, bytes);
	if (hash == held->hash[row]) {
		return false;
	}
	memcpy(to, from, bytes);
	held->hash[row] = hash;
	return true;
}

/* somebody else drew into the buffer: `rows` from `row` on are not known any more */
static inline void
sfs_forget(struct sfs_rows *held, uint32_t row, uint32_t rows)
{
	for (uint32_t i = row; i < SFS_ROWS_MAX && i - row < rows; i++) {
		held->hash[i] = 0;
	}
}

/* do two buffers hold the same picture, as far as is known? */
static inline bool
sfs_same(const struct sfs_rows *a, const struct sfs_rows *b, uint32_t rows)
{
	if (rows == 0 || rows > SFS_ROWS_MAX) {
		return false;
	}
	for (uint32_t i = 0; i < rows; i++) {
		if (a->hash[i] == 0 || a->hash[i] != b->hash[i]) {
			return false;
		}
	}
	return true;
}

#endif /* HAKIOS_SWEETFB_SCAN_H */
