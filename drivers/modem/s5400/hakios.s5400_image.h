/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.s5400_image.h: what goes to the modem at its start and in which words: the parts modem.bin's table names, in the
 * order they are sent, and the messages of the download on the boot channel. Plain C over bytes: no kernel, no state. Host test:
 * tools/modem/s5400-codec-test.sh.
 *
 * The facts are from a separate reader's page on the phone's own files (docs/pixel10-modem.md says how that was kept apart).
 * The images are signed and the modem's own ROM and boot loader check them: nothing here changes a byte of one, and nothing is
 * asked of the AP's secure world, which has no part in this modem's start.
 */
#ifndef HAKIOS_S5400_IMAGE_H
#define HAKIOS_S5400_IMAGE_H

#include "hakios.sipc_toc.h"

#define S5400_TABLE_READ        512u            /* of modem.bin's start: room for 16 entries */
#define S5400_TABLE_MOST        16u
#define S5400_FIRST_PIECE       0xb400u         /* of BOOT; the ROM takes this much first, the rest is the second piece */
#define S5400_BOOT_MOST         0x40000u
#define S5400_PART_MOST         0x8000000u      /* 128 MB: nothing of it is larger */
#define S5400_CHUNK             0xc000u         /* data bytes in one message */

/* where a part's bytes come from */
enum s5400_from { S5400_FROM_IMAGE, S5400_FROM_RF, S5400_FROM_NV, S5400_FROM_NV_PROTECTED, S5400_FROM_ZEROS };

struct s5400_part {
	uint8_t from;                           /* enum s5400_from */
	bool sum;                               /* its checksum is sent after it */
	uint32_t at, size, crc;                 /* in modem.bin; the table's own checksum, passed on as it is */
};

struct s5400_image {
	struct toc_entry toc[S5400_TABLE_MOST + 1];
	uint32_t entries;                       /* those the count says, the table's own among them */
	uint32_t boot_at, boot_size;
	uint32_t last;                          /* the last number that is sent */
};

/* four parts have an entry in the table and their bytes elsewhere */
static inline enum s5400_from
s5400_part_from(const struct toc_entry *e)
{
	static const struct {
		const char *name;
		enum s5400_from from;
	} own[] = {
		{ "RF_CFG", S5400_FROM_RF }, { "NV_NORM", S5400_FROM_NV }, { "NV_PROT", S5400_FROM_NV_PROTECTED }, { "REPLAY", S5400_FROM_ZEROS },
	};

	for (uint32_t i = 0; i < sizeof(own) / sizeof(own[0]); i++) {
		if (strncmp(e->name, own[i].name, sizeof(e->name)) == 0) {
			return own[i].from;
		}
	}
	return S5400_FROM_IMAGE;
}

/*
 * modem.bin's table read and checked, before anything has power. NULL, or what is wrong with it. `file` is the file's size.
 * The table counts itself: its number is how many entries follow it and are for the modem (what comes after those, a text about
 * the build, is not sent).
 */
static inline const char *
s5400_image_read(const uint8_t head[S5400_TABLE_READ], uint64_t file, struct s5400_image *image)
{
	const struct toc_entry *boot;
	uint32_t n = sipc_toc_parse(head, image->toc, S5400_TABLE_MOST);

	if (n == 0 || strncmp(image->toc[0].name, "TOC", sizeof(image->toc[0].name)) != 0) {
		return "it does not begin with a table of contents";
	}
	image->entries = image->toc[0].number + 1;
	if (image->toc[0].number < 2 || image->entries > n) {
		return "its table counts more than it has";
	}
	boot = &image->toc[1];
	if (strncmp(boot->name, "BOOT", sizeof(boot->name)) != 0 || sipc_toc_find(image->toc, image->entries, "RF_CFG") == NULL ||
	    sipc_toc_find(image->toc, image->entries, "PSP") == NULL) {
		return "its table is not one of this modem's (BOOT first, PSP, RF_CFG)";
	}
	if (boot->size <= S5400_FIRST_PIECE || boot->size > S5400_BOOT_MOST) {
		return "its boot loader has a size this does not know";
	}
	for (uint32_t i = 0; i < image->entries; i++) {
		const struct toc_entry *e = &image->toc[i];

		if (e->size == 0 || e->size > S5400_PART_MOST ||
		    (s5400_part_from(e) == S5400_FROM_IMAGE && ((i != 0 && e->offset == 0) || (uint64_t)e->offset + e->size > file))) {
			return "a part of it lies past its end";
		}
	}
	image->boot_at = boot->offset;
	image->boot_size = boot->size;
	image->last = image->entries - 1;
	return NULL;
}

/*
 * The part sent under number `n`, 1 to image->last: a place in the table, not the entry's own number, which one of them has
 * wrong. Number 1 is the table itself: BOOT, whose place that is, is in by then. NULL, or why not.
 */
static inline const char *
s5400_image_part(const struct s5400_image *image, uint32_t n, struct s5400_part *part)
{
	const struct toc_entry *e;

	if (n < 1 || n > image->last) {
		return "there is no such part";
	}
	e = &image->toc[n == 1 ? 0 : n];
	*part = (struct s5400_part){ .from = (uint8_t)s5400_part_from(e), .at = e->offset, .size = e->size, .crc = e->crc,
		.sum = strncmp(e->name, "MAIN", sizeof(e->name)) == 0 };
	return NULL;
}

/* the words of the download: what is said of part n, and what the modem says back to it */
enum s5400_say { S5400_SAY_BEGIN, S5400_SAY_DATA, S5400_SAY_SUM, S5400_SAY_END, S5400_SAY_ALL };

static inline uint32_t
s5400_word(enum s5400_say say, uint32_t n)
{
	static const uint32_t words[] = { 0xa100, 0xa10b, 0xa301, 0xa10d, 0xa400 };

	return words[say] + (say == S5400_SAY_ALL ? 0 : 16 * n);
}

static inline uint32_t
s5400_answer(enum s5400_say say, uint32_t n)
{
	static const uint32_t words[] = { 0xc100, 0xc10b, 0xc300, 0xc10d, 0xc400 };

	return words[say] + (say == S5400_SAY_ALL ? 0 : 16 * n);
}

#define S5400_DATA_HEAD         12u

/* the head of a piece of part n: `count` bytes from `at` of `size` */
static inline void
s5400_data_head(uint8_t head[S5400_DATA_HEAD], uint32_t n, uint32_t size, uint32_t at, uint32_t count)
{
	uint32_t word = s5400_word(S5400_SAY_DATA, n);

	head[0] = (uint8_t)word;
	head[1] = (uint8_t)(word >> 8);
	head[2] = (uint8_t)(count + 8);
	head[3] = (uint8_t)((count + 8) >> 8);
	memcpy(head + 4, &size, 4);
	memcpy(head + 8, &at, 4);
}

#endif /* HAKIOS_S5400_IMAGE_H */
