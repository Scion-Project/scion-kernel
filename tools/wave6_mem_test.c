// SPDX-License-Identifier: MIT-0
/* tools/wave6_mem_test.c: drivers/media/wave6/hakios.wave6_mem.h, the sizes against numbers worked out by hand */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.wave6_mem.h"

static unsigned long checks, failed;
#define CHECK(cond) do { checks++; if (!(cond)) { failed++; if (failed < 30) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } } while (0)

static bool
is(struct wave6_ref_bytes r, uint32_t luma, uint32_t chroma, uint32_t luma_table, uint32_t chroma_table, uint32_t motion, uint32_t small)
{
	return r.luma == luma && r.chroma == chroma && r.luma_table == luma_table && r.chroma_table == chroma_table &&
	    r.motion == motion && r.small == small;
}

static void
sizes(void)
{
	/* 1920x1088: 1920 wide is on 32 already; the tables' rows are on 256 (2048, 1024) and 64 (1088) */
	CHECK(is(wave6_ref_size(W6_STD_HEVC_DEC, 1920, 1088, 8), 2088960, 1044480, 69632, 34816, 139264, 0));
	CHECK(is(wave6_ref_size(W6_STD_H264_DEC, 1920, 1088, 8), 2088960, 1044480, 69632, 34816, 652800, 0));
	CHECK(is(wave6_ref_size(W6_STD_HEVC_DEC, 1920, 1088, 10), 2400 * 1088, 1216 * 1088, 69632, 34816, 139264, 0));
	/* 1920x1080 encoded: HEVC codes 1080, H.264 1088; the strides are (w + 63) on 64 and (w + 31) on 32, halved (976, kept in 992) */
	CHECK(is(wave6_ref_size(W6_STD_HEVC_ENC, 1920, 1080, 8), 1984 * 1088, 992 * 1088, 69632, 34816, 30 * 17 * 128, 480 * 288));
	CHECK(is(wave6_ref_size(W6_STD_H264_ENC, 1920, 1080, 8), 1984 * 1088, 992 * 1088, 69632, 34816, 4 * 68 * 16, 480 * 288));
	CHECK(is(wave6_ref_size(W6_STD_HEVC_ENC, 1920, 1080, 10), 2496 * 1088, 1248 * 1088, 69632, 34816, 30 * 17 * 128, 480 * 288));
	/* small and crooked: 100x70 */
	CHECK(is(wave6_ref_size(W6_STD_HEVC_DEC, 100, 70, 8), 128 * 96, 64 * 96, 1024, 1024, 16 * 8 * 16, 0));
	CHECK(is(wave6_ref_size(W6_STD_H264_DEC, 100, 70, 8), 128 * 96, 64 * 96, 1024, 1024, 8 * 5 * 80, 0));
	CHECK(is(wave6_ref_size(W6_STD_H264_ENC, 520, 200, 8), 640 * 224, 288 * 224, 768 * 256 / 32, 512 * 256 / 32, 2 * 13 * 16, 144 * 64));
	/* six pictures at 1080p: the 19 and 22 MB the header names */
	struct wave6_ref_bytes r = wave6_ref_size(W6_STD_HEVC_DEC, 1920, 1088, 8);

	CHECK(6 * wave6_ref_total(&r) >> 20 == 19);
	r = wave6_ref_size(W6_STD_H264_DEC, 1920, 1088, 8);
	CHECK(6 * wave6_ref_total(&r) >> 20 == 22);
	CHECK(wave6_enc_luma_stride(1920) == 1984 && wave6_enc_luma_stride(1921) == 1984 && wave6_enc_luma_stride(1922) == 2048);
	CHECK(wave6_enc_chroma_stride(1920) == 976 && wave6_enc_chroma_stride(1922) == 992);
	/* the largest there is does not wrap */
	r = wave6_ref_size(W6_STD_HEVC_DEC, 8192, 8192, 10);
	CHECK(r.luma == 10240u * 8192 && r.chroma == 5120u * 8192);
}

static void
arena(void)
{
	struct wave6_arena a;
	struct wave6_ref refs[32];
	struct wave6_ref_bytes r = wave6_ref_size(W6_STD_HEVC_ENC, 640, 480, 8);
	uint64_t need = wave6_session_bytes(W6_STD_HEVC_ENC, 0x80000, 0x100001, 640, 480, 8, 3);

	CHECK(!wave6_arena_open(&a, 0, 4096));
	CHECK(!wave6_arena_open(&a, 4096, 0));
	CHECK(!wave6_arena_open(&a, 4097, 4096));
	CHECK(!wave6_arena_open(&a, 4096, 4097));
	CHECK(!wave6_arena_open(&a, 1ull << 40, 4096));
	CHECK(wave6_arena_open(&a, 0xfffffff000ull, 4096));
	CHECK(!wave6_arena_open(&a, 0xfffff000ull, 8192));      /* over a 4 GB line */
	CHECK(wave6_arena_open(&a, 0xfffff000ull, 4096));
	CHECK(!wave6_arena_open(&a, 0x100000000ull, 0x100001000ull));
	CHECK(wave6_arena_open(&a, 0x100000000ull, 0x100000000ull));
	/* the whole of a session fits what wave6_session_bytes says, to the page */
	CHECK(wave6_arena_open(&a, 0x200000000ull, need));
	CHECK(wave6_arena_take(&a, 0x80000) == 0x200000000ull);
	CHECK(wave6_arena_take(&a, 0x100001) == 0x200080000ull);
	CHECK(wave6_arena_take(&a, W6_AR_BYTES) == 0x200181000ull);
	CHECK(wave6_refs_take(&a, &r, 3, refs));
	CHECK(a.at == a.end);
	CHECK(refs[0].luma == 0x182000 && refs[0].chroma == refs[0].luma + wave6_up(r.luma, 4096));
	CHECK(refs[0].chroma_half == refs[0].chroma_table + r.chroma_table / 2 && refs[0].small != 0);
	CHECK(refs[1].luma - refs[0].luma == wave6_ref_total(&r) && refs[2].luma - refs[1].luma == wave6_ref_total(&r));
	CHECK(wave6_arena_take(&a, 1) == 0);
	/* one page less, and nothing is taken at all */
	CHECK(wave6_arena_open(&a, 0x200000000ull, 3 * wave6_ref_total(&r) - 4096));
	CHECK(!wave6_refs_take(&a, &r, 3, refs) && a.at == a.base);
	CHECK(!wave6_refs_take(&a, &r, 0, refs));
	CHECK(wave6_arena_open(&a, 0x200000000ull, 0x10000000ull) && wave6_refs_take(&a, &r, 31, refs));
	CHECK(wave6_arena_open(&a, 0x200000000ull, 0x10000000ull) && !wave6_refs_take(&a, &r, 32, refs));
	r = wave6_ref_size(W6_STD_HEVC_DEC, 640, 480, 8);
	CHECK(wave6_arena_open(&a, 0x200000000ull, wave6_session_bytes(W6_STD_HEVC_DEC, 0x80000, 0x100000, 640, 480, 8, 1)));
	CHECK(wave6_arena_take(&a, 0x80000) != 0 && wave6_arena_take(&a, 0x100000) != 0 && wave6_refs_take(&a, &r, 1, refs));
	CHECK(a.at == a.end && refs[0].small == 0);
	CHECK(wave6_arena_take(&a, 0) == 0 && wave6_arena_take(&a, ~0ull) == 0);
	/* the window */
	CHECK(wave6_same_window(&a, 0x2fffff000ull, 4096) && !wave6_same_window(&a, 0x2fffff000ull, 4097));
	CHECK(!wave6_same_window(&a, 0x300000000ull, 16) && !wave6_same_window(&a, 0x100000000ull, 16));
	CHECK(wave6_arena_open(&a, 4096, 4096) && !wave6_same_window(&a, 0, 16) && wave6_same_window(&a, 32, 16));
}

static void
firmware(void)
{
	size_t n = 256u << 10;
	uint8_t *f = calloc(1, n);

	CHECK(wave6_firmware_wrong(NULL, n, n) != NULL);
	CHECK(wave6_firmware_wrong(f, n, n) != NULL);                    /* nothing but zeros */
	f[4095] = 1;
	CHECK(wave6_firmware_wrong(f, n, n) == NULL);
	CHECK(wave6_firmware_wrong(f, W6_FIRMWARE_MIN, n) == NULL);
	CHECK(wave6_firmware_wrong(f, W6_FIRMWARE_MIN - 1, n) != NULL);
	CHECK(wave6_firmware_wrong(f, n, n - 1) != NULL);
	memcpy(f, "\x7f" "ELF", 4);
	CHECK(wave6_firmware_wrong(f, n, n) != NULL);
	memcpy(f, "PK\3\4", 4);
	CHECK(wave6_firmware_wrong(f, n, n) != NULL);
	memcpy(f, "\x1f\x8b\x08\x00", 4);
	CHECK(wave6_firmware_wrong(f, n, n) != NULL);
	memcpy(f, "\x28\xb5\x2f\xfd", 4);
	CHECK(wave6_firmware_wrong(f, n, n) != NULL);
	memcpy(f, "\x28\xb5\x2f\xfe", 4);
	CHECK(wave6_firmware_wrong(f, n, n) == NULL);
	free(f);
}

int
main(void)
{
	sizes();
	arena();
	firmware();
	printf("wave6-mem: %lu checks, %lu failed\n", checks, failed);
	return failed != 0;
}
