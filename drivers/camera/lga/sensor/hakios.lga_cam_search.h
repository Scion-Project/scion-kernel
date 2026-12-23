/* SPDX-License-Identifier: MIT-0 */
/*
 * One of the lists of hakios.lga_cam_table.h looked for in a big file that is read in pieces. The first place whose pairs
 * begin the list is taken, and the whole list from there has to hold up; a second try elsewhere is not made.
 *
 * Plain C, tested as hakios.lga_fe.h says. Not run on a phone.
 */
#ifndef _HAKIOS_LGA_CAM_SEARCH_H_
#define _HAKIOS_LGA_CAM_SEARCH_H_

#include "hakios.lga_cam_table.h"

#define LGA_CAM_SEARCHES        3               /* the lists there are */

struct lga_cam_search {
	/* the file's size into *size and, with length not 0, that piece of it; 0 or an errno. `at` a multiple of `align` */
	int (*part)(void *ctx, uint64_t at, uint8_t *to, uint32_t length, uint64_t *size);
	void *ctx;
	const struct lga_cam_table *want;
	uint8_t *buffer;
	uint32_t buffer_bytes, align;           /* the buffer: a multiple of align, and at least two of it */
	uint8_t *table;                         /* LGA_CAM_TABLE_BYTES(want): the list, when it was found */
	uint64_t found;                         /* where in the file */
};

/* `length` bytes from any place `at`, through the buffer */
static inline int
lga_cam_search_copy(struct lga_cam_search *s, uint64_t at, uint8_t *to, uint32_t length)
{
	uint64_t size = 0;
	while (length > 0) {
		const uint64_t from = at - at % s->align;
		const uint32_t skip = (uint32_t)(at - from), room = s->buffer_bytes - skip, n = length < room ? length : room;
		const int error = s->part(s->ctx, from, s->buffer, skip + n, &size);
		if (error != 0) {
			return error;
		}
		for (uint32_t i = 0; i < n; i++) {
			to[i] = s->buffer[skip + i];
		}
		at += n;
		to += n;
		length -= n;
	}
	return 0;
}

static inline const char *
lga_cam_search(struct lga_cam_search *s)
{
	const uint32_t before = s->want->before * LGA_CAM_PAIR, bytes = LGA_CAM_TABLE_BYTES(s->want);
	uint64_t size = 0;
	if (s->part(s->ctx, 0, NULL, 0, &size) != 0) {
		return "the phone's camera package is not where it should be";
	}
	/* the pieces overlap by one `align`, so a beginning that lies across two of them is whole in the second */
	for (uint64_t at = 0; at < size; at += s->buffer_bytes - s->align) {
		const uint32_t n = size - at < s->buffer_bytes ? (uint32_t)(size - at) : s->buffer_bytes;
		if (s->part(s->ctx, at, s->buffer, n, &size) != 0) {
			return "the phone's camera package could not be read";
		}
		for (uint32_t i = 0; i + LGA_CAM_TABLE_KEY_BYTES <= n; i += 8) {
			if (!lga_cam_table_at(s->want, s->buffer + i)) {
				continue;
			}
			if (at + i < before || size - (at + i - before) < bytes) {
				return "a sensor's settings run over the end of the package";
			}
			s->found = at + i - before;
			if (lga_cam_search_copy(s, s->found, s->table, bytes) != 0) {
				return "the phone's camera package could not be read";
			}
			return lga_cam_table_whole(s->want, s->table);
		}
	}
	return "a sensor's settings are not in the phone's camera package";
}

#endif /* _HAKIOS_LGA_CAM_SEARCH_H_ */
