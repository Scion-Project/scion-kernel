/* SPDX-License-Identifier: MIT-0 */
/* drivers/soc/pstore/hakios.pstore_ram.h on a computer: tools/pstore-ram-test.sh */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.pstore_ram.h"

static unsigned checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* The zone, and Linux's reader of it (fs/pstore/ram_core.c: persistent_ram_post_init and persistent_ram_save_old). */
struct zone {
	uint8_t *mem;
	uint32_t size;
	unsigned stores, bad_headers, out_of_zone;
};

static uint32_t
z32(const struct zone *z, uint32_t off)
{
	return (uint32_t)z->mem[off] | (uint32_t)z->mem[off + 1] << 8 | (uint32_t)z->mem[off + 2] << 16 | (uint32_t)z->mem[off + 3] << 24;
}

/* what Linux would show of the zone as it is now: the length, or -1 if it would throw the zone away */
static long
linux_reads(const struct zone *z, uint8_t *out)
{
	uint32_t ring = z->size - 12, start = z32(z, 4), size = z32(z, 8);

	if (z32(z, 0) != 0x43474244u || size > ring || start > size) {
		return -1;
	}
	memcpy(out, z->mem + 12 + start, size - start);
	memcpy(out + (size - start), z->mem + 12, start);
	return (long)size;
}

static void
after_store(struct zone *z)
{
	z->stores++;
	/* a restart may come after any store: the header has to be one Linux takes, or all zeros in its signature while a new zone is made */
	if (z32(z, 0) != 0) {
		uint32_t ring = z->size - 12;
		if (z32(z, 0) != 0x43474244u || z32(z, 8) > ring || z32(z, 4) > z32(z, 8)) {
			z->bad_headers++;
		}
	}
}

static uint32_t
m_rd32(void *ctx, uint32_t off)
{
	struct zone *z = ctx;
	if (off + 4 > z->size) {
		z->out_of_zone++;
		return 0;
	}
	return z32(z, off);
}

static void
m_wr32(void *ctx, uint32_t off, uint32_t v)
{
	struct zone *z = ctx;
	if (off + 4 > 12) {             /* 32-bit stores are the header's only */
		z->out_of_zone++;
		return;
	}
	z->mem[off] = (uint8_t)v; z->mem[off + 1] = (uint8_t)(v >> 8); z->mem[off + 2] = (uint8_t)(v >> 16); z->mem[off + 3] = (uint8_t)(v >> 24);
	after_store(z);
}

static void
m_wr8(void *ctx, uint32_t off, uint8_t v)
{
	struct zone *z = ctx;
	if (off < 12 || off >= z->size) {       /* bytes go after the header and inside the zone */
		z->out_of_zone++;
		return;
	}
	z->mem[off] = v;
	after_store(z);
}

static struct zone
zone_new(uint32_t size, uint8_t fill)
{
	struct zone z = { malloc(size), size, 0, 0, 0 };
	memset(z.mem, fill, size);
	return z;
}

static struct pstore_ram
ram_on(struct zone *z)
{
	struct pstore_ram p = { m_rd32, m_wr32, m_wr8, z, 0, 0xdeadbeefu, 0xfeedfaceu };   /* (not opened; the rest is whatever was there) */
	return p;
}

/* a zone of `zone_size` that starts as `fill`, `n` bytes written: Linux must read the last min(n, ring) of them, at every step */
static void
run(uint32_t zone_size, uint8_t fill, uint32_t n)
{
	struct zone z = zone_new(zone_size, fill);
	struct pstore_ram p = ram_on(&z);
	uint32_t ring = zone_size - 12;
	uint8_t *want = malloc(n + 1), *got = malloc(ring);

	CHECK(pstore_ram_open(&p, zone_size) == 0);
	CHECK(linux_reads(&z, got) == 0);
	for (uint32_t i = 0; i < n; i++) {
		want[i] = (uint8_t)(i * 131u + 7u);
		pstore_ram_putc(&p, want[i]);
		uint32_t have = i + 1 < ring ? i + 1 : ring;
		long len = linux_reads(&z, got);
		if (len != (long)have || memcmp(got, want + (i + 1 - have), have) != 0) {
			failed++;
			printf("FAILED: zone %u, byte %u: Linux reads %ld bytes, %u wanted, or not the last ones\n", zone_size, i, len, have);
			break;
		}
	}
	checks++;
	CHECK(z.bad_headers == 0 && z.out_of_zone == 0);
	free(want); free(got); free(z.mem);
}

int
main(void)
{
	/* empty, zeroed, and 0xff-filled zones (RAM after power-on is anything), short and long runs, exactly full, wrapped many times */
	static const uint32_t sizes[] = { 28, 29, 44, 76, 4096 + 12 };
	for (unsigned s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
		uint32_t ring = sizes[s] - 12;
		static const uint8_t fills[] = { 0x00, 0xff, 0x5a };
		for (unsigned f = 0; f < 3; f++) {
			run(sizes[s], fills[f], 0);
			run(sizes[s], fills[f], 1);
			run(sizes[s], fills[f], ring - 1);
			run(sizes[s], fills[f], ring);
			run(sizes[s], fills[f], ring + 1);
			run(sizes[s], fills[f], ring * 5 + 3);
		}
	}

	/* too small a zone is not opened, nothing is read or stored, and writing to it does nothing */
	{
		struct zone z = zone_new(64, 0x11);
		struct pstore_ram p = ram_on(&z);
		CHECK(pstore_ram_open(&p, 27) == -1 && p.ring == 0);
		CHECK(pstore_ram_open(&p, 0) == -1);
		pstore_ram_putc(&p, 'x');
		CHECK(z.stores == 0 && z.out_of_zone == 0);
		for (unsigned i = 0; i < 64; i++) {
			CHECK(z.mem[i] == 0x11);
		}
		free(z.mem);
	}

	/* a writer never opened writes nothing */
	{
		struct zone z = zone_new(64, 0);
		struct pstore_ram p = ram_on(&z);
		pstore_ram_putc(&p, 'x');
		CHECK(z.stores == 0);
		free(z.mem);
	}

	/* what the boot shim left (start 0, size n: its own form) is kept, and the kernel's bytes follow it */
	{
		struct zone z = zone_new(76, 0);
		struct pstore_ram p = ram_on(&z);
		uint8_t got[64];
		m_wr32(&z, 0, 0x43474244u); memcpy(z.mem + 12, "shim says hi\n", 13); m_wr32(&z, 8, 13); m_wr32(&z, 4, 0);
		CHECK(pstore_ram_open(&p, 76) == 13);
		CHECK(linux_reads(&z, got) == 13 && memcmp(got, "shim says hi\n", 13) == 0);
		for (const char *c = "xnu too\n"; *c; c++) {
			pstore_ram_putc(&p, (uint8_t)*c);
		}
		CHECK(linux_reads(&z, got) == 21 && memcmp(got, "shim says hi\nxnu too\n", 21) == 0);
		CHECK(z.bad_headers == 0 && z.out_of_zone == 0);
		free(z.mem);
	}

	/* what Linux's own writer left: not full (start == size), and full with its oldest byte in the middle */
	{
		struct zone z = zone_new(28, 0);        /* a ring of 16 */
		struct pstore_ram p = ram_on(&z);
		uint8_t got[16];
		m_wr32(&z, 0, 0x43474244u); memcpy(z.mem + 12, "abcde", 5); m_wr32(&z, 8, 5); m_wr32(&z, 4, 5);
		CHECK(pstore_ram_open(&p, 28) == 5);
		pstore_ram_putc(&p, 'f');
		CHECK(linux_reads(&z, got) == 6 && memcmp(got, "abcdef", 6) == 0);
		free(z.mem);

		z = zone_new(28, 0);
		p = ram_on(&z);
		m_wr32(&z, 0, 0x43474244u); memcpy(z.mem + 12, "89abcdef01234567", 16); m_wr32(&z, 8, 16); m_wr32(&z, 4, 8);
		CHECK(linux_reads(&z, got) == 16 && memcmp(got, "0123456789abcdef", 16) == 0);
		CHECK(pstore_ram_open(&p, 28) == 16);
		pstore_ram_putc(&p, 'X'); pstore_ram_putc(&p, 'Y');
		CHECK(linux_reads(&z, got) == 16 && memcmp(got, "23456789abcdefXY", 16) == 0);
		CHECK(z.bad_headers == 0 && z.out_of_zone == 0);
		free(z.mem);
	}

	/* headers Linux would throw away are not kept: another signature, a size over the ring, a start over the size */
	{
		static const uint32_t bad[][3] = { { 0x43474245u, 0, 4 }, { 0, 0, 4 }, { 0x43474244u, 0, 17 }, { 0x43474244u, 5, 4 },
		                                   { 0x43474244u, 0xffffffffu, 0xffffffffu } };
		for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
			struct zone z = zone_new(28, 0x77);
			struct pstore_ram p = ram_on(&z);
			uint8_t got[16];
			z.mem[0] = (uint8_t)bad[i][0]; z.mem[1] = (uint8_t)(bad[i][0] >> 8); z.mem[2] = (uint8_t)(bad[i][0] >> 16); z.mem[3] = (uint8_t)(bad[i][0] >> 24);
			for (int w = 1; w < 3; w++) {
				for (int b = 0; b < 4; b++) {
					z.mem[4 * w + b] = (uint8_t)(bad[i][w] >> (8 * b));
				}
			}
			CHECK(pstore_ram_open(&p, 28) == 0);
			pstore_ram_putc(&p, 'k');
			CHECK(linux_reads(&z, got) == 1 && got[0] == 'k');
			CHECK(z.bad_headers == 0 && z.out_of_zone == 0);
			free(z.mem);
		}
	}

	/* the limits of what is valid, as Linux has them */
	CHECK(pstore_ram_valid(0x43474244u, 0, 0, 16) && pstore_ram_valid(0x43474244u, 16, 16, 16) && pstore_ram_valid(0x43474244u, 0, 16, 16));
	CHECK(!pstore_ram_valid(0x43474244u, 0, 17, 16) && !pstore_ram_valid(0x43474244u, 9, 8, 16) && !pstore_ram_valid(0x44424743u, 0, 0, 16));

	printf("pstore-ram-test: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
