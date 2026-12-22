/* SPDX-License-Identifier: MIT-0 */
/*
 * The UFS driver's pure parts on this machine: the sense data of a response (drivers/storage/ufs/host/hakios.ufshc_sense.h)
 * and a logical unit's GPT header (drivers/storage/ufs/partition/hakios.ufs_gpt.h), against made-up responses and headers, every
 * edge on both sides. Built and run by tools/ufs-pure-test.sh, which also shows that broken copies of the headers fail.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* libkern's crc32: zlib's IEEE CRC-32 (reflected, 0xedb88320) */
static uint32_t
crc32(uint32_t crc, const void *buf, size_t len)
{
	const uint8_t *p = buf;

	crc = ~crc;
	while (len--) {
		crc ^= *p++;
		for (int k = 0; k < 8; k++) {
			crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
		}
	}
	return ~crc;
}

#include "hakios.ufshc_sense.h"
#include "hakios.ufs_gpt.h"

static int checks, failed;

static void
check(int ok, const char *what)
{
	checks++;
	if (!ok) {
		failed++;
		printf("FAIL: %s\n", what);
	}
}

static int
same(const char *a, const char *b)
{
	return a == b || (a != NULL && b != NULL && strcmp(a, b) == 0);
}

/* a response UPIU whose data segment is the 2-byte sense length and the sense bytes given */
static void
response(uint8_t *r, const uint8_t *sense, uint32_t len)
{
	memset(r, 0xee, 512);
	r[32] = (uint8_t)(len >> 8), r[33] = (uint8_t)len;
	memcpy(r + 34, sense, len < 32 ? len : 32);
}

static void
sense_tests(void)
{
	uint8_t r[512], s[32];
	uint32_t key, asc, ascq;
	const char *e;

	/* fixed format, current (0x70) and deferred (0x71), with and without the valid bit: unit attention 6/29/00 */
	for (int f = 0; f < 4; f++) {
		memset(s, 0, sizeof(s));
		s[0] = (uint8_t)((f & 1 ? 0x71 : 0x70) | (f & 2 ? 0x80 : 0));
		s[2] = 0x06 | 0xf0, s[12] = 0x29, s[13] = 0x01;
		response(r, s, 18);
		key = asc = ascq = 99;
		e = ufshc_sense(r, 20, &key, &asc, &ascq);
		check(e == NULL && key == 6 && asc == 0x29 && ascq == 1, "fixed-format sense: key, asc, ascq");
	}
	/* fixed format of 14 bytes is enough, 13 is not */
	memset(s, 0, sizeof(s));
	s[0] = 0x70, s[2] = 0x02, s[12] = 0x04, s[13] = 0x01;
	response(r, s, 14);
	key = asc = ascq = 99;
	check(ufshc_sense(r, 16, &key, &asc, &ascq) == NULL && key == 2 && asc == 4 && ascq == 1, "fixed format, 14 bytes");
	response(r, s, 13);
	key = asc = ascq = 99;
	check(ufshc_sense(r, 15, &key, &asc, &ascq) == NULL && key == 99 && asc == 99 && ascq == 99, "fixed format, 13 bytes: not read");
	/* descriptor format (0x72, 0x73): 4 bytes are enough, 3 are not */
	for (int f = 0; f < 2; f++) {
		memset(s, 0, sizeof(s));
		s[0] = (uint8_t)(f ? 0x73 : 0x72), s[1] = 0x05 | 0x70, s[2] = 0x24, s[3] = 0x00;
		response(r, s, 4);
		key = asc = ascq = 99;
		check(ufshc_sense(r, 6, &key, &asc, &ascq) == NULL && key == 5 && asc == 0x24 && ascq == 0, "descriptor-format sense");
		response(r, s, 3);
		key = asc = ascq = 99;
		check(ufshc_sense(r, 5, &key, &asc, &ascq) == NULL && key == 99, "descriptor format, 3 bytes: not read");
	}
	/* another response code: nothing taken */
	for (int code = 0; code < 0x80; code++) {
		if (code >= 0x70 && code <= 0x73) {
			continue;
		}
		memset(s, 0x5a, sizeof(s));
		s[0] = (uint8_t)code;
		response(r, s, 18);
		key = asc = ascq = 99;
		check(ufshc_sense(r, 20, &key, &asc, &ascq) == NULL && key == 99 && asc == 99 && ascq == 99, "an unknown response code");
	}
	/* the sense length against the segment: equal to seg - 2 is right, one more is a protocol error */
	memset(s, 0, sizeof(s));
	s[0] = 0x70;
	response(r, s, 18);
	check(ufshc_sense(r, 20, &key, &asc, &ascq) == NULL, "sense length = segment - 2");
	check(same(ufshc_sense(r, 19, &key, &asc, &ascq), "sense length"), "sense length = segment - 1: refused");
	check(same(ufshc_sense(r, 2, &key, &asc, &ascq), "sense length"), "a segment of the length alone, sense said 18: refused");
	response(r, s, 0);
	check(ufshc_sense(r, 2, &key, &asc, &ascq) == NULL, "no sense data");
	/* no data segment (0 or 1 byte): the sense length is not even read */
	response(r, s, 300);
	key = asc = ascq = 99;
	check(ufshc_sense(r, 0, &key, &asc, &ascq) == NULL && key == 99, "no data segment");
	check(ufshc_sense(r, 1, &key, &asc, &ascq) == NULL && key == 99, "a data segment of one byte");
}

#define UNIT 1000000ull

static void
put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24);
}

static void
put64(uint8_t *p, uint64_t v)
{
	put32(p, (uint32_t)v), put32(p + 4, (uint32_t)(v >> 32));
}

struct hdr { uint32_t rev, hsize, count, esize; uint64_t own, backup, first, last, elba; int crc_off; const char *magic; };

static const struct hdr GOOD = { 0x00010000, 92, 128, 128, 1, UNIT - 1, 6, UNIT - 6, 2, 0, "EFI PART" };

static void
make(uint8_t *h, struct hdr d)
{
	memset(h, 0, 4096);
	memcpy(h, d.magic, 8);
	put32(h + 8, d.rev), put32(h + 12, d.hsize), put64(h + 24, d.own), put64(h + 32, d.backup), put64(h + 40, d.first);
	put64(h + 48, d.last), put64(h + 72, d.elba), put32(h + 80, d.count), put32(h + 84, d.esize), put32(h + 88, 0x12345678);
	put32(h + 16, crc32(0, h, d.hsize <= 4096 ? d.hsize : 92) + (uint32_t)d.crc_off);
}

static const char *
run(struct hdr d, struct ufs_gpt_head *g)
{
	static uint8_t h[4096];

	make(h, d);
	return ufs_gpt_head_check(h, UNIT, g);
}

#define HEAD "the header's revision, size or own LBA"
#define GEOM "its geometry (entries, usable range, backup header)"

static void
gpt_tests(void)
{
	struct ufs_gpt_head g;
	struct hdr d;
	uint8_t h[4096];

	check(run(GOOD, &g) == NULL && g.count == 128 && g.tblocks == 4 && g.elba == 2 && g.first == 6 && g.last == UNIT - 6 &&
	    g.backup == UNIT - 1, "a right header: taken, with its geometry");
	make(h, GOOD);
	(void)ufs_gpt_head_check(h, UNIT, &g);
	check(h[16] == 0 && h[17] == 0 && h[18] == 0 && h[19] == 0, "the CRC field is zero after the check");
	d = GOOD, d.hsize = 512;
	check(run(d, &g) == NULL, "a header of 512 bytes, its CRC over all of it");
	d = GOOD, d.hsize = 4096;
	check(run(d, &g) == NULL, "a header of 4096 bytes");
	d = GOOD, d.magic = "EFI PARU";
	check(same(run(d, &g), "no GPT header"), "the signature");
	d = GOOD, d.rev = 0x00010001;
	check(same(run(d, &g), HEAD), "the revision");
	d = GOOD, d.hsize = 91;
	check(same(run(d, &g), HEAD), "a header of 91 bytes");
	d = GOOD, d.hsize = 4097;
	check(same(run(d, &g), HEAD), "a header of 4097 bytes (the CRC would run off the block)");
	d = GOOD, d.own = 2;
	check(same(run(d, &g), HEAD), "the header's own LBA not 1");
	d = GOOD, d.crc_off = 1;
	check(same(run(d, &g), "the header's CRC"), "the header's CRC off by one");
	d = GOOD, d.esize = 256;
	check(same(run(d, &g), GEOM), "entries of 256 bytes");
	d = GOOD, d.count = 0;
	check(same(run(d, &g), GEOM), "no entries");
	d = GOOD, d.count = 256, d.first = 2 + 8;
	check(run(d, &g) == NULL && g.tblocks == 8, "256 entries");
	d = GOOD, d.count = 257, d.first = 2 + 9;
	check(same(run(d, &g), GEOM), "257 entries");
	d = GOOD, d.elba = ~0ull - 2, d.first = 6;
	check(same(run(d, &g), GEOM), "an entries' block at 2^64 - 3: its end wraps to before the usable blocks, refused");
	d = GOOD, d.count = 33, d.first = 2 + 2;
	check(run(d, &g) == NULL && g.tblocks == 2, "33 entries: two blocks");
	d = GOOD, d.count = 33, d.first = 2 + 1;
	check(same(run(d, &g), GEOM), "33 entries with only one block before the usable range");
	d = GOOD, d.elba = 1;
	check(same(run(d, &g), GEOM), "entries at LBA 1, over the header");
	d = GOOD, d.first = 5;
	check(same(run(d, &g), GEOM), "the usable range over the entries");
	d = GOOD, d.last = 5;
	check(same(run(d, &g), GEOM), "the usable range's end before its start");
	d = GOOD, d.last = 6;
	check(run(d, &g) == NULL, "a usable range of one block");
	d = GOOD, d.last = UNIT, d.backup = UNIT + 1;
	check(same(run(d, &g), GEOM), "the usable range past the unit");
	d = GOOD, d.backup = UNIT - 6;
	check(same(run(d, &g), GEOM), "the backup header inside the usable range");
	d = GOOD, d.backup = UNIT;
	check(same(run(d, &g), GEOM), "the backup header past the unit");
	d = GOOD, d.last = UNIT - 2;
	check(run(d, &g) == NULL, "the backup header right after the usable range");
}

/* the code as it stood inside hc_scsi_result() and ufs_own_gpt() before the headers, copied verbatim, for the sweep */
static const char *
old_sense(volatile const uint8_t *r, uint32_t seg, uint32_t *k, uint32_t *a, uint32_t *q)
{
	uint32_t key = *k, asc = *a, ascq = *q;

	if (seg >= 2) {
		uint32_t sense_len = (uint32_t)r[32] << 8 | r[33];
		volatile const uint8_t *sense = r + 34;

		if (sense_len > seg - 2) {
			return "sense length";
		}
		if (sense_len >= 14 && ((sense[0] & 0x7f) == 0x70 || (sense[0] & 0x7f) == 0x71)) {
			key = sense[2] & 0xf, asc = sense[12], ascq = sense[13];
		} else if (sense_len >= 4 && ((sense[0] & 0x7f) == 0x72 || (sense[0] & 0x7f) == 0x73)) {
			key = sense[1] & 0xf, asc = sense[2], ascq = sense[3];
		}
	}
	*k = key, *a = asc, *q = ascq;
	return NULL;
}

static uint32_t
ufs_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t
ufs_le64(const uint8_t *p)
{
	return (uint64_t)ufs_le32(p) | (uint64_t)ufs_le32(p + 4) << 32;
}

static const char *
old_gpt(uint8_t *h, uint64_t blocks, struct ufs_gpt_head *g)
{
	uint32_t count, esize, hsize, crc, tblocks;
	uint64_t elba, first, last, backup;

	hsize = ufs_le32(h + 12);
	count = ufs_le32(h + 80);
	esize = ufs_le32(h + 84);
	elba = ufs_le64(h + 72);
	first = ufs_le64(h + 40);
	last = ufs_le64(h + 48);
	backup = ufs_le64(h + 32);
	if (memcmp(h, "EFI PART", 8) != 0) {
		return "no GPT header";
	}
	if (ufs_le32(h + 8) != 0x00010000 || hsize < 92 || hsize > 4096 || ufs_le64(h + 24) != 1) {
		return "the header's revision, size or own LBA";
	}
	crc = ufs_le32(h + 16);
	*(uint32_t *)(h + 16) = 0;
	if (crc32(0, h, hsize) != crc) {
		return "the header's CRC";
	}
	tblocks = (count * 128 + 4095) / 4096;
	if (esize != 128 || count == 0 || count > 256 || elba < 2 || first < elba + tblocks || last < first ||
	    last >= blocks || backup <= last || backup >= blocks) {
		return "its geometry (entries, usable range, backup header)";
	}
	g->count = count, g->tblocks = tblocks, g->elba = elba, g->first = first, g->last = last, g->backup = backup;
	return NULL;
}

static uint64_t rng = 0x9e3779b97f4a7c15ull;

static uint32_t
rnd(void)
{
	rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17;
	return (uint32_t)(rng >> 16);
}

/* a value near one of the edges the checks have, or anything */
static uint64_t
near(uint64_t edge)
{
	switch (rnd() % 4) {
	case 0: return edge;
	case 1: return edge + 1;
	case 2: return edge - 1;
	default: return rnd() % 3 ? rnd() % 1200000 : ((uint64_t)rnd() << 32 | rnd());
	}
}

static void
sweep(void)
{
	static uint8_t r[512], h1[4096], h2[4096];
	int same_sense = 1, same_gpt = 1, taken = 0;

	for (int i = 0; i < 300000; i++) {
		uint32_t k1 = 7, a1 = 8, q1 = 9, k2 = 7, a2 = 8, q2 = 9, seg = rnd() % 64, len = rnd() % 40;
		static const uint8_t codes[] = { 0x70, 0x71, 0x72, 0x73, 0xf0, 0xf1, 0xf2, 0xf3, 0x74, 0x6f, 0x00 };

		for (int b = 0; b < 512; b++) {
			r[b] = (uint8_t)rnd();
		}
		r[32] = rnd() % 8 ? 0 : (uint8_t)rnd(), r[33] = (uint8_t)len, r[34] = codes[rnd() % sizeof(codes)];
		if (!same(old_sense(r, seg, &k1, &a1, &q1), ufshc_sense(r, seg, &k2, &a2, &q2)) || k1 != k2 || a1 != a2 || q1 != q2) {
			same_sense = 0;
		}
	}
	for (int i = 0; i < 100000; i++) {
		struct ufs_gpt_head g1 = { 0 }, g2 = { 0 };
		struct hdr d = GOOD;
		uint64_t blocks = near(UNIT);
		const char *e1, *e2;

		d.rev = rnd() % 16 ? d.rev : rnd();
		d.hsize = (uint32_t)(rnd() % 3 ? (rnd() % 2 ? near(92) : near(4096)) : 92);
		d.count = (uint32_t)(rnd() % 2 ? near(rnd() % 2 ? 256 : 1) : near(128));
		d.esize = rnd() % 16 ? 128 : rnd() % 300;
		d.own = rnd() % 16 ? 1 : near(1);
		d.elba = rnd() % 2 ? near(2) : 2;
		d.first = near(d.elba + (d.count * 128 + 4095) / 4096);
		d.last = rnd() % 2 ? near(d.first) : near(blocks);
		d.backup = rnd() % 2 ? near(d.last) : near(blocks);
		d.crc_off = rnd() % 8 ? 0 : 1;
		d.magic = rnd() % 32 ? "EFI PART" : "EFI PARt";
		make(h1, d);
		memcpy(h2, h1, 4096);
		e1 = old_gpt(h1, blocks, &g1);
		e2 = ufs_gpt_head_check(h2, blocks, &g2);
		if (d.elba + (d.count * 128 + 4095) / 4096 < d.elba) {
			/* the code before it let the entries' end wrap; the check refuses that now (gpt_tests) */
			check(e2 != NULL, "an entries' block whose end wraps: refused");
			continue;
		}
		if (e2 != NULL) {
			g2 = (struct ufs_gpt_head){ 0 };
		}
		taken += e1 == NULL;
		if (!same(e1, e2) || memcmp(&g1, &g2, sizeof(g1)) != 0 || memcmp(h1, h2, 4096) != 0) {
			same_gpt = 0;
		}
	}
	check(same_sense, "the sense decode: the same answer as the code before it, over 300,000 made-up responses");
	check(same_gpt, "the GPT header check: the same answer, geometry and block as the code before it, over 100,000 headers");
	check(taken > 500, "the GPT sweep takes some headers, not only refuses");
	printf("sweep: %d of 100000 GPT headers taken\n", taken);
}

/* what a write does about each answer: every status and sense key, and the additional codes that matter */
static void
verdict_tests(void)
{
	for (uint32_t status = 0; status <= 0x100; status++) {
		enum ufshc_verdict want = status == 0 ? UFSHC_DONE : status == 0x08 || status == 0x28 ? UFSHC_AGAIN_LATER : UFSHC_FAILED;

		if (status != 2) {
			check(ufshc_verdict(status, 6, 0x29, 0) == want, "a status other than CHECK CONDITION: its sense data does not count");
			check(!ufshc_cache_lost(status, 6, 0x29), "no CHECK CONDITION, no lost cache");
		}
	}
	for (uint32_t key = 0; key < 16; key++) {
		enum ufshc_verdict want = key == 1 || key == 6 || key == 0xb ? UFSHC_AGAIN : key == 7 ? UFSHC_PROTECTED : UFSHC_FAILED;

		check(ufshc_verdict(2, key, 0x29, 0) == want, "CHECK CONDITION: the sense key decides");
		check(ufshc_cache_lost(2, key, 0x29) == (key == 6), "a reset is a unit attention");
		check(!ufshc_cache_lost(2, key, 0x28), "another unit attention loses nothing");
	}
	check(ufshc_verdict(2, 2, 4, 1) == UFSHC_AGAIN_LATER, "becoming ready: again later");
	check(ufshc_verdict(2, 2, 4, 2) == UFSHC_FAILED && ufshc_verdict(2, 2, 5, 1) == UFSHC_FAILED, "not ready for another reason: failed");
	check(ufshc_verdict(UFSHC_NO_STATUS, 0, 0, 0) == UFSHC_FAILED, "no answer at all: never sent again");
}

int
main(void)
{
	sense_tests();
	verdict_tests();
	gpt_tests();
	sweep();
	printf("ufs_pure_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
