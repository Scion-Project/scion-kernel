// SPDX-License-Identifier: MIT-0
/*
 * One property of a flattened device tree, by its node's path: for a driver that wants a value the phone's own boot loader
 * has put into its tree (the Pixel 10: abl_fdt= says where that tree lies). Read only, every offset checked against the
 * room the caller mapped, so a damaged tree gives "not there" and never a read past the end. From the published format
 * (the Devicetree Specification, chapter 5). Plain C, no kernel headers: tools/lga-wifi-test.sh runs it on a computer.
 */
#ifndef _HAKIOS_FDT_RO_H_
#define _HAKIOS_FDT_RO_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FDT_RO_MAGIC    0xd00dfeedu
#define FDT_RO_DEPTH    16

static inline uint32_t
fdt_ro_be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* the tree's whole size by its header, or 0 when the 8 bytes here are not the start of one */
static inline uint32_t
fdt_ro_size(const uint8_t *fdt)
{
	return fdt_ro_be32(fdt) == FDT_RO_MAGIC ? fdt_ro_be32(fdt + 4) : 0;
}

/* the string at p (at most room bytes to go) is the first n bytes of want, and ends there */
static inline bool
fdt_ro_is(const uint8_t *p, uint32_t room, const char *want, size_t n)
{
	if (room <= n || p[n] != 0) {
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		if (p[i] != (uint8_t)want[i]) {
			return false;
		}
	}
	return true;
}

/*
 * The property `property` of the node at `path` ("/chosen/config"): where its value is in the tree and how long, or false.
 * Names match whole, a unit address with them.
 */
static inline bool
fdt_ro_property(const uint8_t *fdt, size_t room, const char *path, const char *property, const uint8_t **value, uint32_t *length)
{
	uint32_t total, at, end, names, names_size, depth = 0, matched = 0, parts = 0;
	const char *part[FDT_RO_DEPTH];
	size_t part_length[FDT_RO_DEPTH], property_length = 0;

	if (fdt == NULL || room < 40 || (total = fdt_ro_size(fdt)) < 40 || total > room) {
		return false;
	}
	at = fdt_ro_be32(fdt + 8);
	names = fdt_ro_be32(fdt + 12);
	names_size = fdt_ro_be32(fdt + 32);
	end = fdt_ro_be32(fdt + 36);
	if (at > total || end > total - at || names > total || names_size > total - names || (at & 3) != 0) {
		return false;
	}
	end += at;
	while (property[property_length] != 0) {
		property_length++;
	}
	for (const char *p = path; *p != 0;) {
		while (*p == '/') {
			p++;
		}
		if (*p == 0) {
			break;
		}
		if (parts == FDT_RO_DEPTH) {
			return false;
		}
		part[parts] = p;
		while (*p != 0 && *p != '/') {
			p++;
		}
		part_length[parts] = (size_t)(p - part[parts]);
		parts++;
	}
	/* depth: open nodes with the root; matched: how many of them, the root first, are the path's */
	while (at + 4 <= end) {
		uint32_t token = fdt_ro_be32(fdt + at);

		at += 4;
		if (token == 1) {
			uint32_t start = at;

			while (at < end && fdt[at] != 0) {
				at++;
			}
			if (at == end) {
				return false;
			}
			if (depth == 0 || (matched == depth && depth <= parts &&
			    fdt_ro_is(fdt + start, end - start, part[depth - 1], part_length[depth - 1]))) {
				matched = depth + 1;
			}
			depth++;
			at = (at + 4) & ~3u;
		} else if (token == 2) {
			if (depth == 0) {
				return false;
			}
			if (matched == depth) {
				if (matched == parts + 1) {
					return false;           /* the node is over, and it had no such property */
				}
				matched--;
			}
			depth--;
		} else if (token == 3) {
			uint32_t n, name;

			if (end - at < 8) {
				return false;
			}
			n = fdt_ro_be32(fdt + at);
			name = fdt_ro_be32(fdt + at + 4);
			at += 8;
			if (n > end - at || name >= names_size) {
				return false;
			}
			if (depth == parts + 1 && matched == depth &&
			    fdt_ro_is(fdt + names + name, names_size - name, property, property_length)) {
				*value = fdt + at;
				*length = n;
				return true;
			}
			at = (at + n + 3) & ~3u;
		} else if (token != 4) {
			return false;                           /* the end (9), or no tree */
		}
	}
	return false;
}

#endif /* _HAKIOS_FDT_RO_H_ */
