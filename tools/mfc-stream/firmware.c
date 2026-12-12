// SPDX-License-Identifier: MIT-0
/*
 * tools/mfc-stream/firmware.c: parts 5 and 6 of tools/mfc_stream_test.c: the firmware file's checks, the version register's
 * decoding and the block's memory layout; and the firmware file read out of an ext4 image through the read-only reader
 * the kernel uses on the phone's VENDOR partition.
 */
#include "mfc-stream/test.h"

/* ---- 5. the firmware's rules ---- */

static void
fill(uint8_t *p, size_t bytes)
{
	for (size_t i = 0; i < bytes; i++) {
		p[i] = (uint8_t)rnd(256);
	}
}

void
test_firmware(void)
{
	uint8_t *fw = malloc(MFC_FW_ROOM + 4096);
	struct mfc_fw_layout l;
	struct mfc_fw_version v;

	fill(fw, MFC_FW_ROOM + 4096);
	CHECK(mfc_fw_check(fw, 682192) == MFC_FW_OK, "a file of the size of LineageOS 24's");
	CHECK(mfc_fw_check(fw, MFC_FW_LEAST) == MFC_FW_OK && mfc_fw_check(fw, MFC_FW_LEAST - 1) == MFC_FW_SHORT, "the least size");
	CHECK(mfc_fw_check(fw, MFC_FW_ROOM) == MFC_FW_OK && mfc_fw_check(fw, MFC_FW_ROOM + 1) == MFC_FW_LONG, "the most size");
	CHECK(mfc_fw_check(fw, 0) == MFC_FW_SHORT && mfc_fw_check(NULL, 682192) == MFC_FW_SHORT, "nothing");
	{
		/* in a block of exactly the size, so that the tail's check reading past it is caught */
		uint8_t *copy = exact(fw, 682192);

		CHECK(mfc_fw_check(copy, 682192) == MFC_FW_OK, "the exact one");
		memset(copy, 0, 4096);
		CHECK(mfc_fw_check(copy, 682192) == MFC_FW_BLANK, "a head of zeros");
		copy[4095] = 1;
		CHECK(mfc_fw_check(copy, 682192) == MFC_FW_OK, "a head of zeros but one byte");
		memset(copy + 682192 - 4096, 0xff, 4096);
		CHECK(mfc_fw_check(copy, 682192) == MFC_FW_BLANK, "a tail of ff (erased flash)");
		copy[682192 - 4096] = 0;
		CHECK(mfc_fw_check(copy, 682192) == MFC_FW_OK, "a tail of ff but one byte");
		free(copy);
	}
	for (int f = MFC_FW_OK; f <= MFC_FW_BLANK; f++) {
		CHECK(strcmp(mfc_fw_fault_name((enum mfc_fw_fault)f), "?") != 0, "fault %d has no name", f);
	}
	CHECK(mfc_fw_crc32((const uint8_t *)"123456789", 9) == 0xcbf43926u, "CRC-32's check value");
	CHECK(mfc_fw_crc32(fw, 0) == 0, "CRC-32 of nothing");

	/* FW_VERSION: 'D' 18-03-28 is plausible; what a dead or absent block reads is not */
	v = mfc_fw_version(0x44180328u);
	CHECK(v.plausible && v.year == 18 && v.month == 3 && v.day == 28 && v.kind == 'D', "%u-%u-%u %c", v.year, v.month, v.day, v.kind);
	v = mfc_fw_version(0x00191231u);
	CHECK(v.plausible && v.year == 19 && v.month == 12 && v.day == 31 && v.kind == '?', "a date with no kind");
	CHECK(!mfc_fw_version(0).plausible && !mfc_fw_version(0xffffffffu).plausible, "all zeros, all ones");
	CHECK(!mfc_fw_version(0x44181328u).plausible, "month 13");
	CHECK(!mfc_fw_version(0x44180332u).plausible, "day 32");
	CHECK(!mfc_fw_version(0x44180300u).plausible, "day 0");
	CHECK(!mfc_fw_version(0x441a0328u).plausible, "a year that is not decimal");
	CHECK(!mfc_fw_version(0x4418031au).plausible, "a day that is not decimal");

	/* the window: stage 1's 32 MB under the panel's carve-out, and what is refused */
	/* a start's ending: only a firmware that answered twice and names a date is left running; every other ending
	 * (the first of them is the only one stage 1 stopped) has the block's processor stopped again */
	for (int first = 0; first <= 1; first++) {
		for (int init = 0; init <= 1; init++) {
			for (int date = 0; date <= 1; date++) {
				enum mfc_start end = mfc_start_end(first, init, date);
				bool runs = first && init && date;

				CHECK((end == MFC_START_RUNS) == runs, "answers %d %d, date %d: ending %d", first, init, date, end);
				CHECK(mfc_start_must_stop(end) == !runs, "answers %d %d, date %d (%s): %s", first, init, date,
				    mfc_start_name(end), runs ? "a running firmware stopped" : "THE PROCESSOR LEFT RUNNING");
				CHECK(strcmp(mfc_start_name(end), "?") != 0, "ending %d has no name", end);
			}
		}
	}
	CHECK(mfc_start_end(false, true, true) == MFC_START_SILENT && mfc_start_end(true, false, true) == MFC_START_NO_INIT &&
	    mfc_start_end(true, true, false) == MFC_START_NO_DATE, "which ending");
	CHECK(mfc_fw_layout(0xCE000000u, 32u << 20, &l) && l.image == 0xCE000000u && l.context == 0xCE100000u && l.sessions == 0xCE108000u &&
	    l.sessions_bytes == (32u << 20) - 0x108000u, "the 32 MB window: %#x %#x %#x %#x", l.image, l.context, l.sessions, l.sessions_bytes);
	CHECK(l.sessions + (uint64_t)l.sessions_bytes == 0xD0000000ull, "the window's end");
	CHECK(mfc_fw_layout(0xCE000000u, 0x108000, &l) && l.sessions_bytes == 0, "a window of the firmware alone");
	CHECK(!mfc_fw_layout(0xCE000000u, 0x107000, &l), "a window a page too small");
	CHECK(!mfc_fw_layout(0xCE000800u, 32u << 20, &l) && !mfc_fw_layout(0xCE000000u, (32u << 20) + 1, &l), "not page aligned");
	CHECK(mfc_fw_layout(0xFFE00000u, 0x200000, &l) && l.sessions + (uint64_t)l.sessions_bytes == 0x100000000ull, "up to 4 GB exactly");
	CHECK(!mfc_fw_layout(0xFFE00000u, 0x201000, &l), "past 4 GB");
	CHECK(!mfc_fw_layout(0x100000000ull, 32u << 20, &l) && !mfc_fw_layout(0x8C0000000ull, 32u << 20, &l), "above 4 GB");
	CHECK(!mfc_fw_layout(0, ~0ull & ~0xfffull, &l), "a size that wraps");
	free(fw);
}

/* ---- 6. the firmware file out of an ext4 image ---- */

struct image {
	int fd;
	uint64_t reads, bytes;
};

static int
image_read(void *ctx, uint64_t off, void *dst, uint32_t len)
{
	struct image *im = ctx;
	ssize_t n = pread(im->fd, dst, len, (off_t)off);

	im->reads++;
	im->bytes += len;
	return n == (ssize_t)len ? 0 : EIO;
}

static const char *fault_words[] = { "ok", "short", "long", "blank" };

int
test_image(int argc, char **argv)
{
	struct image im = { .fd = open(argv[1], O_RDONLY) };       /* read only: there is no other way in */
	uint8_t *blk = malloc(65536), *blk2 = malloc(65536), *dst = malloc(MFC_FW_ROOM);
	enum mfc_fw_fault fault = MFC_FW_OK;
	uint64_t size = 0;
	int e;

	if (im.fd < 0 || argc < 3) {
		printf("usage: mfc_stream_test IMAGE EXPECTED_FILE | IMAGE --errno N | IMAGE --fault NAME\n");
		return 2;
	}
	e = mfc_fw_from_partition(image_read, &im, blk, blk2, 65536, dst, &size, &fault);
	if (strcmp(argv[2], "--errno") == 0 && argc > 3) {
		CHECK(e == atoi(argv[3]), "%s: errno %d, expected %s", argv[1], e, argv[3]);
		CHECK(e == 0 || size == 0 || e == ENOSPC, "%s: an error with a size", argv[1]);
	} else if (strcmp(argv[2], "--fault") == 0 && argc > 3) {
		CHECK(e == 0, "%s: errno %d", argv[1], e);
		CHECK(e == 0 && strcmp(fault_words[fault], argv[3]) == 0, "%s: %s, expected %s", argv[1], fault_words[fault], argv[3]);
	} else {
		FILE *f = fopen(argv[2], "rb");
		uint8_t *want = malloc(MFC_FW_ROOM + 1);
		size_t n = f != NULL ? fread(want, 1, MFC_FW_ROOM + 1, f) : 0;

		CHECK(e == 0 && fault == MFC_FW_OK, "%s: errno %d, %s", argv[1], e, mfc_fw_fault_name(fault));
		CHECK(size == n && n != 0 && memcmp(dst, want, n) == 0, "%s: %llu bytes read, the file has %zu, or they differ", argv[1],
		    (unsigned long long)size, n);
		CHECK(mfc_fw_crc32(dst, size) == mfc_fw_crc32(want, n), "CRC-32");
		if (f != NULL) {
			fclose(f);
		}
		free(want);
		printf("%s: %s read through the ext4 reader: %llu bytes, CRC-32 %08x, %llu reads of %llu bytes in all\n", argv[1], MFC_FW_PATH,
		    (unsigned long long)size, mfc_fw_crc32(dst, size), (unsigned long long)im.reads, (unsigned long long)im.bytes);
	}
	close(im.fd);
	free(blk);
	free(blk2);
	free(dst);
	return failures != 0;
}

