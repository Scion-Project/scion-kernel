// SPDX-License-Identifier: MIT-0
/*
 * drivers/soc/lga/gpu/hakios.lga_gpu_fw.h on a computer (tools/lga-gpu-fw-test.sh, under the sanitizers): a made-up
 * firmware image of the real one's shape (no byte of the real one is here or needed), each way a file can be the
 * wrong one, the GPU's private memory as a model that refuses reads and counts writes outside it or out of order,
 * and the hand-over message compared byte for byte with one written out here. Every number is restated.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include "hakios.lga_gpu_fw.h"

static unsigned checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

enum { IMAGE = 0x54000, FILE_LEN = IMAGE + 4 };          /* the real file is 344,068 bytes */

static void p16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void p32(uint8_t *p, uint32_t v) { p16(p, v); p16(p + 2, v >> 16); }
static uint32_t g32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* A file of the firmware's shape, of any image length: filler that says where it is, then the marks. */
static const uint32_t type7[9] = { 1, 2, 3, 4, 5, 1, 5 }, size7[9] = { 0x20000, 0xa000, 0x3000, 0xc000, 0x4000, 0x10000, 0x840 };

static uint8_t *
image_of(uint32_t len, uint32_t head, uint32_t n, const uint32_t *type, const uint32_t *size)
{
	uint8_t *f = malloc(len + 4), *img = f + 4, *info = img + len - 0x1000;

	for (uint32_t i = 0; i < len; i++) {
		img[i] = (uint8_t)(i * 7 + (i >> 9));
	}
	p32(f, len);
	p32(img, 1);
	p32(img + 0x864, 0x46555047);
	memset(info, 0, 0x1000);
	p32(info, 3);
	p32(info + 4, head);
	p32(info + 8, n);
	p32(info + 12, 24);
	p32(info + 16, 0x099004bc);
	p32(info + 20, 0x00470002);
	p16(info + 32, 26);
	p16(info + 34, 1);
	for (unsigned i = 0; i < n; i++) {
		if (head + i * 24 + 8 <= 0x1000) {
			p32(info + head + i * 24 + 4, type[i]);
		}
		if (head + i * 24 + 20 <= 0x1000) {              /* a table that runs off the image is not written there */
			p32(info + head + i * 24 + 16, size[i]);
		}
	}
	p32(img + len - 0x800, 41);
	p32(img + len - 0x800 + 4, 0x1badd00d);
	return f;
}

static uint8_t *
image(uint32_t len)
{
	return image_of(len, 0x40, 7, type7, size7);
}

/* A file that is right but for its sections' table: said to be the firmware or not. */
static bool
taken(uint32_t head, uint32_t n, const uint32_t *type, const uint32_t *size)
{
	uint8_t *f = image_of(IMAGE, head, n, type, size);
	struct lga_gpu_fw fw = { 0 };
	const bool yes = lga_gpu_fw_check(f, FILE_LEN, &fw) == NULL;

	free(f);
	return yes;
}

/* One change to a good file, and what has to be said of it: not NULL. */
static void
wrong(uint32_t at, uint32_t value, const char *what)
{
	uint8_t *f = image(IMAGE);
	struct lga_gpu_fw fw = { 0 };
	const char *why;

	p32(f + at, value);
	why = lga_gpu_fw_check(f, FILE_LEN, &fw);
	checks++;
	if (why == NULL || fw.body != NULL) {
		failed++;
		printf("FAILED: taken for the firmware: %s\n", what);
	}
	free(f);
}

static void
files(void)
{
	const uint32_t info = 4 + IMAGE - 0x1000, foot = 4 + IMAGE - 0x800;
	uint8_t *f = image(IMAGE);
	struct lga_gpu_fw fw = { 0 };
	const char *why;

	CHECK(lga_gpu_fw_check(f, FILE_LEN, &fw) == NULL);
	CHECK(fw.hdr == f + 4 && fw.hdr_size == 0x1000 && fw.body == f + 4 + 0x1000 && fw.body_size == IMAGE - 0x1000);
	CHECK(lga_gpu_fw_check(f, FILE_LEN - 4, &fw) != NULL && lga_gpu_fw_check(f, 3, &fw) != NULL && lga_gpu_fw_check(f, 0, &fw) != NULL);
	free(f);
	CHECK(strcmp(LGA_GPU_FW_NAME, "rgx.fw.71.2.2448.1212") == 0);
	wrong(0, IMAGE + 4, "a length word that is the file's and not the image's");
	wrong(4, 2, "another header version");
	wrong(4 + 0x864, 0x46555048, "no header mark");
	wrong(foot, 40, "another interface version");
	wrong(foot + 4, 0x1badd00e, "no footer mark");
	wrong(info, 2, "another kind of description");
	wrong(info + 4, 0x2c, "a description's head too short");
	wrong(info + 4, 0x1000 - 24, "entries past the image's end");
	/* refused before anything is read where it points: 4 GiB on there may be memory, which another check then refuses */
	f = image(IMAGE);
	p32(f + info + 4, 0xfffffff0);
	why = lga_gpu_fw_check(f, FILE_LEN, &fw);
	CHECK(why != NULL && strstr(why, "description of itself") != NULL);
	free(f);
	wrong(info + 8, 0, "no sections");
	wrong(info + 8, 9, "too many sections");
	wrong(info + 12, 32, "entries of another size");
	wrong(info + 16, 0x099004bd, "another core, low word");
	wrong(info + 20, 0x00470003, "another core, high word");
	wrong(info + 32, 27 | 1 << 16, "another major version");
	wrong(info + 32, 26 | 2 << 16, "another minor version");
	wrong(info + 0x40 + 4, 0, "a section of type 0");
	wrong(info + 0x40 + 4, 6, "a section of type 6");
	wrong(info + 0x40 + 16, 0x20004, "code of another size");
	wrong(info + 0x40 + 24 + 16, 0x9000, "data of another size");
	wrong(info + 0x40 + 48 + 16, 0x4000, "read-only data of another size");
	wrong(info + 0x40 + 72 + 16, 0xd000, "core memory code of another size");
	wrong(info + 0x40 + 6 * 24 + 16, 0x844, "core memory data of another size");
	wrong(info + 0x40 + 16, 0xfffe0000, "a size that wraps the sum");
	{
		/* tables that are right in everything but one thing */
		const uint32_t type9[9] = { 1, 2, 3, 4, 5, 1, 5, 1, 1 }, size9[9] = { 0x10000, 0xa000, 0x3000, 0xc000, 0x4000, 0x10000, 0x840, 0x8000, 0x8000 };
		const uint32_t type0[8] = { 1, 2, 3, 4, 5, 1, 5, 0 }, size0[8] = { 0x20000, 0xa000, 0x3000, 0xc000, 0x4000, 0x10000, 0x840, 0x100 };
		const uint32_t wraps[7] = { 0xfffe0000, 0xa000, 0x3000, 0xc000, 0x4000, 0x50000, 0x840 };
		uint8_t *tail, *tiny = malloc(12);

		CHECK(taken(0x40, 7, type7, size7) && taken(0x30, 7, type7, size7) && taken(0x1000 - 7 * 24, 7, type7, size7));
		CHECK(taken(0x40, 8, type9, (const uint32_t[]){ 0x10000, 0xa000, 0x3000, 0xc000, 0x4000, 0x10000, 0x840, 0x10000 }));
		CHECK(!taken(0x1000 - 12, 1, type7, size7));    /* an entry whose size would be read past the image */
		CHECK(!taken(0x28, 7, type7, size7));           /* a head shorter than the description's own fields */
		CHECK(!taken(0x40, 9, type9, size9));           /* more sections than the table holds */
		CHECK(!taken(0x40, 8, type0, size0));           /* a section of no type beside the right ones */
		CHECK(!taken(0x40, 7, type7, wraps));           /* sizes whose sum wraps to the right one */
		/* a right image with more after it is not the file */
		f = image(0x2000);
		tail = malloc(0x3004);
		memcpy(tail, f, 0x2004);
		memset(tail + 0x2004, 0, 0x1000);
		CHECK(lga_gpu_fw_check(tail, 0x2004, &fw) == NULL && lga_gpu_fw_check(tail, 0x3004, &fw) != NULL);
		free(tail);
		free(f);
		/* a file too short to hold a header: nothing before it is read */
		p32(tiny, 8);
		p32(tiny + 4, 1);
		p32(tiny + 8, 0);
		CHECK(lga_gpu_fw_check(tiny, 12, &fw) != NULL);
		free(tiny);
	}
	/* the longest body that fits where it goes, and one word more; lengths that cannot be */
	f = image(0x55000);
	CHECK(lga_gpu_fw_check(f, 0x55004, &fw) == NULL && fw.body_size == 0x54000);
	free(f);
	f = image(0x55004);
	CHECK(lga_gpu_fw_check(f, 0x55008, &fw) != NULL);
	free(f);
	f = image(0x2000);
	CHECK(lga_gpu_fw_check(f, 0x2004, &fw) == NULL);
	p32(f, 0x1ffc);
	CHECK(lga_gpu_fw_check(f, 0x2000, &fw) != NULL);         /* shorter than a header and a description */
	free(f);
	f = image(0x2002);
	CHECK(lga_gpu_fw_check(f, 0x2006, &fw) != NULL);         /* not whole words */
	free(f);
}

/* the private memory: written only, inside it only, cleared first, each part in rising order */
static struct {
	uint8_t bytes[0x200000];
	uint32_t writes, zeros, outside, disorder, last;
	bool cleared;
} mem;

static void
mem_wr32(void *ctx, uint32_t off, uint32_t v)
{
	*(unsigned *)ctx += 1;
	if (off > 0x200000 - 4 || (off & 3) != 0) {
		mem.outside++;
		return;
	}
	if (!mem.cleared) {
		if (v != 0 || off != mem.zeros * 4) {
			mem.disorder++;
		}
		if (++mem.zeros == 0x200000 / 4) {
			mem.cleared = true;
		}
	} else {
		if (off != 0x3c000 && off != 0x90000 && off != mem.last + 4) {
			mem.disorder++;
		}
		mem.writes++;
	}
	mem.last = off;
	p32(mem.bytes + off, v);
}

static void
placing(void)
{
	uint8_t *f = image(IMAGE), odd[0x1000];
	struct lga_gpu_fw fw = { 0 };
	unsigned calls = 0;

	memset(mem.bytes, 0xa5, sizeof(mem.bytes));
	CHECK(lga_gpu_fw_check(f, FILE_LEN, &fw) == NULL);
	lga_gpu_fw_place(&fw, mem_wr32, &calls);
	CHECK(mem.cleared && mem.outside == 0 && mem.disorder == 0 && calls == 0x200000 / 4 + IMAGE / 4 && mem.writes == IMAGE / 4);
	CHECK(memcmp(mem.bytes + 0x3c000, f + 4 + 0x1000, IMAGE - 0x1000) == 0);
	CHECK(memcmp(mem.bytes + 0x90000, f + 4, 0x1000) == 0);
	for (uint32_t off = 0; off < 0x200000; off += 4) {
		const bool body = off >= 0x3c000 && off < 0x3c000 + IMAGE - 0x1000, hdr = off >= 0x90000 && off < 0x91000;

		if (!body && !hdr && g32(mem.bytes + off) != 0) {
			failed++;
			printf("FAILED: private memory at %x is neither the image nor clear\n", off);
			break;
		}
	}
	checks++;
	free(f);
	/* a body that does not end on a word: its last word padded with zero, nothing read past its end */
	memset(&mem, 0, sizeof(mem));
	memset(odd, 0xee, sizeof(odd));
	fw.hdr = odd;
	fw.hdr_size = 0x1000;
	fw.body_size = 0x1002;
	{
		uint8_t *exact = malloc(0x1002);                /* the sanitizer sees a read past this */

		memset(exact, 0x77, 0x1002);
		fw.body = exact;
		lga_gpu_fw_place(&fw, mem_wr32, &calls);
		CHECK(g32(mem.bytes + 0x3c000 + 0x1000) == 0x00007777 && g32(mem.bytes + 0x3c000 + 0xffc) == 0x77777777 &&
		    g32(mem.bytes + 0x3c000 + 0x1004) == 0 && mem.outside == 0 && mem.disorder == 0);
		free(exact);
	}
}

static void
message(void)
{
	/* the request for the image of the real file's length, written out: seven pieces of memory, two settings */
	static const struct { uint32_t at; uint32_t pa, va, size; } piece[7] = {
		{ 8, 0xb9f3c000, 0, 0x53000 }, { 24, 0xb9f90000, 0, 0x1000 }, { 40, 0xb9f00000, 0, 0x30000 },
		{ 56, 0xba030000, 0, 0xa000 }, { 72, 0xba0e0000, 0, 0x3000 }, { 88, 0xb9f30000, 0xc0030000, 0xc000 },
		{ 104, 0xba03c000, 0xc013c000, 0x5000 },
	};
	uint8_t want[512] = { 0 }, req[512], *f = image(IMAGE);
	struct lga_gpu_fw fw = { 0 };
	uint32_t result = 7;
	uint8_t done[8] = { 1, 0, 0, 0, 0, 0, 0, 0 };

	p32(want, 1);
	p32(want + 4, 1);
	for (unsigned i = 0; i < 7; i++) {
		p32(want + piece[i].at, piece[i].pa);
		p32(want + piece[i].at + 8, piece[i].va);
		p32(want + piece[i].at + 12, piece[i].size);
	}
	p32(want + 120, 1);
	p32(want + 124, 12);
	memset(req, 0xff, sizeof(req));
	CHECK(lga_gpu_fw_check(f, FILE_LEN, &fw) == NULL);
	lga_gpu_fw_request(req, &fw);
	CHECK(memcmp(req, want, 512) == 0);
	for (unsigned i = 0; i < 512 && memcmp(req, want, 512) != 0; i += 4) {
		if (g32(req + i) != g32(want + i)) {
			printf("  word at %u: %x, expected %x\n", i, g32(req + i), g32(want + i));
		}
	}
	CHECK(LGA_GPU_TA_SEND_LEN == 512 && LGA_GPU_TA_SEND_MS == 30000 && LGA_GPU_FW_PA == 0xb9f00000ULL && LGA_GPU_FW_PRIVATE == 0x200000);
	CHECK(lga_gpu_ta_answer(LGA_GPU_TA_SEND, done, 8, &result) == NULL && result == 0);
	free(f);
}

int
main(void)
{
	files();
	placing();
	message();
	printf("lga_gpu_fw_test: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
