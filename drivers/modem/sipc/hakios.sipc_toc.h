/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.sipc_toc.h: the table of contents a Samsung modem's image starts with (the Galaxy S9's RADIO partition, the Pixel
 * 10's modem.bin), and the CRC-32 its entries have (the reflected 0xEDB88320 polynomial, four bits at a time). An entry is 32
 * bytes: a name of at most 12, an offset in the image, an address for the modem, a size, the CRC, a number; one without a name
 * ends the table. Which entries there are, and where they go, is each modem's own. Plain C over bytes: no kernel, no state;
 * included by each modem's driver and by the host tests (tools/modem/shannon-codec-test.sh, tools/modem/s5400-codec-test.sh).
 * It was part of hakios.shannon_toc.h, the S9's, and is the same code moved. Must not: read an image, log, allocate.
 */
#ifndef HAKIOS_SIPC_TOC_H
#define HAKIOS_SIPC_TOC_H

#include <stdint.h>
#include <string.h>

#define SIPC_TOC_ENTRY          32u

struct toc_entry {
	char name[12];
	uint32_t offset, address, size, crc, number;
};

static inline uint32_t
sipc_crc32(const uint8_t *p, uint32_t n)
{
	static const uint32_t nibble[16] = {
		0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
		0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
	};
	uint32_t c = 0xffffffffu;

	while (n-- != 0) {
		c ^= *p++;
		c = nibble[c & 15] ^ (c >> 4);
		c = nibble[c & 15] ^ (c >> 4);
	}
	return ~c;
}

/* the entries of the table at head (at least 32 * max bytes) into toc[max], each name ended; how many there are. The
 * empty entry that ends the table is copied into the slot after the last, as the driver always did. */
static inline uint32_t
sipc_toc_parse(const uint8_t *head, struct toc_entry *toc, uint32_t max)
{
	uint32_t n = 0;

	for (uint32_t i = 0; i < max; i++) {
		struct toc_entry *e = &toc[n];

		memcpy(e, head + 32 * i, sizeof(*e));
		if (e->name[0] == 0) {
			break;
		}
		e->name[sizeof(e->name) - 1] = 0;
		n++;
	}
	return n;
}

static inline const struct toc_entry *
sipc_toc_find(const struct toc_entry *toc, uint32_t n, const char *name)
{
	for (uint32_t i = 0; i < n; i++) {
		if (strncmp(toc[i].name, name, sizeof(toc[i].name)) == 0) {
			return &toc[i];
		}
	}
	return NULL;
}

#endif /* HAKIOS_SIPC_TOC_H */
