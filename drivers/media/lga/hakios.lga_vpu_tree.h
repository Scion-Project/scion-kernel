// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/lga/hakios.lga_vpu_tree.h: whether the phone's own device tree, the one its boot loader handed over, keeps
 * the codec's firmware memory apart, and where this kernel expects it. Plain C over the tree's bytes, bounded on any input
 * (tools/lga_vpu_fw_test.c). It only says yes or no: the address used is always hakios.lga_vpu_hw.h's.
 *
 * It wants exactly one "vpu_fw@a1000000" under /reserved-memory, not disabled, whose one range is that address and size;
 * two cells for an address and two for a size there; and no other reservation that overlaps it.
 *
 * Source: the flattened device tree's format, from the Devicetree Specification (v0.4, chapter 5).
 */
#ifndef HAKIOS_LGA_VPU_TREE_H
#define HAKIOS_LGA_VPU_TREE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "hakios.lga_vpu_hw.h"

#define LGA_VPU_RAM             0x80000000ULL   /* where the phone's memory begins */
#define LGA_VPU_TREE_NODE       "vpu_fw@a1000000"
#define LGA_VPU_TREE_HEADER     40u
#define LGA_VPU_TREE_MOST       (4u << 20)

static inline uint32_t
lga_vpu_tree_be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static inline uint64_t
lga_vpu_tree_be64(const uint8_t *p)
{
	return (uint64_t)lga_vpu_tree_be32(p) << 32 | lga_vpu_tree_be32(p + 4);
}

/* the tree's length by its header, or 0 if this is no tree, or one longer than any phone's; reads LGA_VPU_TREE_HEADER bytes */
static inline uint32_t
lga_vpu_tree_length(const uint8_t *tree)
{
	uint32_t total = lga_vpu_tree_be32(tree + 4);

	return lga_vpu_tree_be32(tree) == 0xd00dfeedu && total >= LGA_VPU_TREE_HEADER && total <= LGA_VPU_TREE_MOST ? total : 0;
}

/*
 * These bytes are where RAM can be (36 bits of address), and nowhere on the firmware's memory; then nor are the pages they are
 * on, as that memory begins and ends with a page.
 */
static inline bool
lga_vpu_tree_apart(uint64_t pa, uint32_t size)
{
	return pa >= LGA_VPU_RAM && pa < 1ULL << 36 && (pa + size <= LGA_VPU_FW_PA || pa >= LGA_VPU_FW_PA + LGA_VPU_FW_RESERVED);
}

/* the text at `at` ends inside its block of `size` bytes */
static inline bool
lga_vpu_tree_text(const uint8_t *block, uint32_t size, uint32_t at)
{
	return at < size && memchr(block + at, 0, size - at) != NULL;
}

/* what is being looked at while the tree goes by */
struct lga_vpu_tree_walk {
	unsigned depth;                 /* 1: the root's own level, 2: its children's, 3: a reservation */
	bool reserved, ours;            /* inside /reserved-memory; inside the firmware's node */
	unsigned found;                 /* right ranges in nodes of that name */
	const char *why;
};

static inline void
lga_vpu_tree_property(struct lga_vpu_tree_walk *w, const char *name, const uint8_t *value, uint32_t len)
{
	if (!w->reserved) {
		return;
	}
	if (w->depth == 2 && (strcmp(name, "#address-cells") == 0 || strcmp(name, "#size-cells") == 0)) {
		if (len != 4 || lga_vpu_tree_be32(value) != 2) {
			w->why = "the reservations are written another way than two cells and two";
		}
	} else if (w->depth == 3 && w->ours && strcmp(name, "status") == 0) {
		if (!((len == 5 && memcmp(value, "okay", 5) == 0) || (len == 3 && memcmp(value, "ok", 3) == 0))) {
			w->why = "the firmware's memory is switched off in the tree";
		}
	} else if (w->depth == 3 && strcmp(name, "reg") == 0) {
		if (w->ours) {
			if (len != 16 || lga_vpu_tree_be64(value) != LGA_VPU_FW_PA || lga_vpu_tree_be64(value + 8) != LGA_VPU_FW_RESERVED) {
				w->why = "the firmware's memory is not where this kernel expects it";
			} else {
				w->found++;
			}
			return;
		}
		for (uint32_t at = 0; len - at >= 16; at += 16) {
			uint64_t base = lga_vpu_tree_be64(value + at), size = lga_vpu_tree_be64(value + at + 8);

			if (base < LGA_VPU_FW_PA + LGA_VPU_FW_RESERVED && (base >= LGA_VPU_FW_PA || size > LGA_VPU_FW_PA - base) && size != 0) {
				w->why = "another reservation overlaps the firmware's memory";
			}
		}
	}
}

/* NULL if the tree has the firmware's memory where it belongs, else why it is not to be used */
static inline const char *
lga_vpu_tree_wrong(const uint8_t *tree, size_t bytes)
{
	struct lga_vpu_tree_walk w = { .depth = 0 };
	uint32_t total = bytes < LGA_VPU_TREE_HEADER ? 0 : lga_vpu_tree_length(tree);
	uint32_t blocks, names, blocks_len, names_len, at = 0;
	bool ended = false;

	if (total == 0 || total > bytes) {
		return "no device tree of the boot loader's";
	}
	blocks = lga_vpu_tree_be32(tree + 8);
	names = lga_vpu_tree_be32(tree + 12);
	names_len = lga_vpu_tree_be32(tree + 32);
	blocks_len = lga_vpu_tree_be32(tree + 36);
	if (blocks > total || blocks_len > total - blocks || names > total || names_len > total - names) {
		return "a damaged device tree";
	}
	tree += blocks;
	while (!ended && w.why == NULL) {
		uint32_t token;

		if (blocks_len - at < 4) {
			return "a damaged device tree";
		}
		token = lga_vpu_tree_be32(tree + at);
		at += 4;
		if (token == 1) {                       /* a node begins */
			const char *name = (const char *)tree + at;

			if (!lga_vpu_tree_text(tree, blocks_len, at)) {
				return "a damaged device tree";
			}
			w.depth++;
			if (w.depth == 2) {
				w.reserved = strcmp(name, "reserved-memory") == 0;
			}
			if (w.depth == 3) {
				w.ours = w.reserved && strcmp(name, LGA_VPU_TREE_NODE) == 0;
			}
			at += (uint32_t)strlen(name) + 1;
		} else if (token == 2) {                /* a node ends */
			if (w.depth == 0) {
				return "a damaged device tree";
			}
			w.depth--;
		} else if (token == 3) {                /* a property: its length, its name's place, its value */
			uint32_t len, name;

			if (blocks_len - at < 8) {
				return "a damaged device tree";
			}
			len = lga_vpu_tree_be32(tree + at);
			name = lga_vpu_tree_be32(tree + at + 4);
			at += 8;
			if (len > blocks_len - at || !lga_vpu_tree_text(tree - blocks + names, names_len, name)) {
				return "a damaged device tree";
			}
			lga_vpu_tree_property(&w, (const char *)tree - blocks + names + name, tree + at, len);
			at += len;
		} else if (token == 9) {
			ended = true;
		} else if (token != 4) {
			return "a damaged device tree";
		}
		at = (at + 3) & ~3u;
		if (at > blocks_len) {
			return "a damaged device tree";
		}
	}
	if (w.why != NULL) {
		return w.why;
	}
	return w.found == 1 ? NULL : "the device tree keeps no memory for the codec's firmware";
}

#endif /* HAKIOS_LGA_VPU_TREE_H */
