/* SPDX-License-Identifier: MIT-0 */
/*
 * The firmware file of the Tensor G5's always-on core (the AoC), "aoc.bin" as it is on the phone's own vendor partition: is
 * it one, does it fit where it has to go, and where are its parts. Plain C with no kernel headers, so that
 * tools/lga_aoc_test.c runs it on a computer (tools/lga-aoc-test.sh). Nothing here decides whether the image may run: the
 * security processor checks its signature, and this kernel never touches a byte of it.
 *
 *   the file      a header with the signatures (its first word says which kind: 1 is 4096 bytes long, 2 is 20480 and has
 *                 the post-quantum ones; 0 would be an unsigned image, which is refused here), then the body
 *   the header    in its last part the image's settings: where the signature allows the body to be, and how much of it
 *   the body      starts with a header of its own: a magic, the length the running image takes (the shared memory
 *                 begins there), where its boot loader and its table of commands are, its version as text
 *
 * The memory is the 48 MB at 0x8d200000 that the phone's device tree keeps for it ("aoc_reserve", no-map; dtb1.dts, the
 * node aoc@9000000 names it). The AoC sees the same memory at 0x98000000.
 *
 * Sources, read for the facts, no code taken: aoc_firmware.c, aoc_firmware.h and aoc.c of private/google-modules/aoc
 * (GPL-2.0, GrapheneOS/kernel_pixel, branch 17-qpr2-muzel); the lengths and the load address of the phone's own file by
 * a separate reader (docs/pixel10-aoc.md). Not yet run on a phone.
 */
#ifndef _HAKIOS_AOC_IMAGE_H_
#define _HAKIOS_AOC_IMAGE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define AOC_MEMORY_PA           0x8d200000u
#define AOC_MEMORY_SIZE         0x03000000u
#define AOC_MEMORY_SEEN         0x98000000u     /* the same memory as the AoC addresses it */

#define AOC_HEADER_1            0x1000u
#define AOC_HEADER_2            0x5000u
#define AOC_SETTINGS_1          2544u           /* the image's settings in the header */
#define AOC_SETTINGS_2          18376u
#define AOC_BODY_MAGIC          0xaabbccddu
#define AOC_BODY_HEADER         156u
#define AOC_VERSION_TEXT        64u
#define AOC_FILE_MOST           AOC_MEMORY_SIZE /* no image can be longer */

struct aoc_image {
	const uint8_t *header, *body;
	uint32_t header_size, body_size;
	bool post_quantum;                      /* which of the security processor's two commands it takes */
	bool release;
	uint32_t shared;                        /* the shared memory: this far behind the start of the body */
	char version[AOC_VERSION_TEXT];
};

static inline uint32_t
aoc_le32(const uint8_t *p)
{
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline bool
aoc_within(uint32_t offset, uint32_t length, uint32_t size)
{
	return offset <= size && length <= size - offset;
}

/* where the header lies for the security processor: right below the shared memory, in the part no body reaches */
static inline uint32_t
aoc_image_header_at(const struct aoc_image *i)
{
	return i->shared - i->header_size;
}

/* NULL and *i, which points into the file; else why it is not an image this phone takes */
static inline const char *
aoc_image_read(const uint8_t *file, uint64_t size, struct aoc_image *i)
{
	const uint8_t *settings, *b;
	uint32_t kind, at;

	memset(i, 0, sizeof(*i));
	if (size < 4 || size > AOC_FILE_MOST) {
		return "a file of a length no image has";
	}
	kind = aoc_le32(file);
	if (kind != 1 && kind != 2) {
		return kind == 0 ? "an image without a signature: never started" : "a header of a kind this kernel does not know";
	}
	i->post_quantum = kind == 2;
	i->header_size = kind == 2 ? AOC_HEADER_2 : AOC_HEADER_1;
	if (size < (uint64_t)i->header_size + AOC_BODY_HEADER) {
		return "a file that ends in its header";
	}
	i->header = file;
	i->body = b = file + i->header_size;
	i->body_size = (uint32_t)size - i->header_size;
	if (aoc_le32(b) != AOC_BODY_MAGIC) {
		return "no image behind the header";
	}
	i->release = aoc_le32(b + 4) == 1;
	i->shared = aoc_le32(b + 12);
	/* its boot loader and its table of commands are in it */
	if (!aoc_within(aoc_le32(b + 24), aoc_le32(b + 28), i->body_size) ||
	    !aoc_within(aoc_le32(b + 32), aoc_le32(b + 36), i->body_size)) {
		return "an image that names parts it does not have";
	}
	/* the version is text with an end, and it is said in the log: nothing but letters */
	for (at = 0; at < AOC_VERSION_TEXT && b[48 + at] != 0; at++) {
		if (b[48 + at] < 0x20 || b[48 + at] > 0x7e) {
			return "a version that is not text";
		}
	}
	if (at == AOC_VERSION_TEXT) {
		return "a version without an end";
	}
	memcpy(i->version, b + 48, at);
	/* what is signed says where the body goes; anywhere else the AoC would not run it */
	settings = file + (kind == 2 ? AOC_SETTINGS_2 : AOC_SETTINGS_1);
	if (aoc_le32(settings + 4) != AOC_MEMORY_PA) {
		return "an image signed for another place in memory";
	}
	if (i->shared % 0x1000 != 0 || i->shared >= AOC_MEMORY_SIZE || i->shared < i->header_size ||
	    i->body_size > i->shared - i->header_size) {
		return "an image that does not fit its memory";
	}
	return NULL;
}

#endif /* _HAKIOS_AOC_IMAGE_H_ */
