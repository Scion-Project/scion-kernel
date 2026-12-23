/* SPDX-License-Identifier: MIT-0 */
/*
 * Host test of drivers/display/sweetsurf/hakios.sweetsurf_attach.h, how the IOSurface stand-in (the xnu fork's
 * SweetSurface.cpp) stores a surface's attachments for selector 27: the struct in is read as IOSurface.framework lays it
 * out, only the fields in the mask and wholly inside the size are stored, nothing else in the page moves, the alpha tag
 * of a straight (not premultiplied) surface reaches a reader as straight, a malformed request is refused, attachments
 * are taken away again (traps 8 and 9), and the boot argument.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../drivers/display/sweetsurf/hakios.sweetsurf_attach.h"

static int failures;

#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
	printf("\n"); } } while (0)

static void
put64(uint8_t *p, uint64_t v)
{
	for (int i = 0; i < 8; i++) {
		p[i] = (uint8_t)(v >> (8 * i));
	}
}

/* a selector 27 struct in as the framework builds it: attachments, size, mask, id */
static void
request(uint8_t in[SSA_IN_BYTES], const uint8_t *att, uint64_t size, uint64_t mask, uint32_t id)
{
	memset(in, 0, SSA_IN_BYTES);
	memcpy(in, att, SSA_BYTES);
	put64(in + 0x88, size);
	put64(in + 0x90, mask);
	in[0x98] = (uint8_t)id;
	in[0x99] = (uint8_t)(id >> 8);
	in[0x9a] = (uint8_t)(id >> 16);
	in[0x9b] = (uint8_t)(id >> 24);
}

/* the page bytes a single field covers */
static int
in_field(uint32_t i, uint32_t off)
{
	return off >= ssa_fields[i].offset && off < (uint32_t)ssa_fields[i].offset + ssa_fields[i].size;
}

int
main(void)
{
	uint8_t att[SSA_BYTES], in[SSA_IN_BYTES], page[SSA_BYTES];
	struct ssa_request req;

	/* the boot argument */
	CHECK(ssa_enabled(0, 0), "no sweetsurfattach=: stores");
	CHECK(!ssa_enabled(1, 0), "sweetsurfattach=0: the old behaviour");
	CHECK(ssa_enabled(1, 1) && ssa_enabled(1, 7), "any other value stores");

	/* the field table: inside the room, not overlapping, and the alpha tag where the readers look */
	for (uint32_t i = 0; i < SSA_FIELDS; i++) {
		CHECK(ssa_fields[i].size > 0 && ssa_fields[i].offset + ssa_fields[i].size <= SSA_BYTES, "field %u in the room", i);
		for (uint32_t j = 0; j < i; j++) {
			CHECK(ssa_fields[i].offset >= ssa_fields[j].offset + ssa_fields[j].size ||
			    ssa_fields[j].offset >= ssa_fields[i].offset + ssa_fields[i].size, "fields %u and %u apart", i, j);
		}
	}
	CHECK(SSA_STATE_OFFSET == 0x34 && SSA_BYTES == 0x84 && SSA_IN_BYTES == 0xa0 && SSA_IN_SIZE == 0x88 &&
	    SSA_IN_MASK == 0x90 && SSA_IN_ID == 0x98, "iOS 27's layout");
	CHECK(ssa_fields[17].offset == 0x65 && ssa_fields[19].offset == 0x74 && ssa_fields[19].size == 0xc &&
	    ssa_fields[21].offset == 0x82 && ssa_fields[21].size == 2, "the newer fields");
	CHECK(ssa_fields[14].offset == SSA_PREMULTIPLIED_ALPHA && ssa_fields[14].size == 1, "bit 14 is the alpha tag at 0x64");
	CHECK(ssa_fields[0].offset == 0 && ssa_fields[0].size == 0x20 && ssa_fields[11].offset == 0x40 &&
	    ssa_fields[11].size == 0x18 && ssa_fields[13].offset == 0x5c && ssa_fields[13].size == 8, "the wide fields");

	/* the struct in */
	for (uint32_t b = 0; b < SSA_BYTES; b++) {
		att[b] = (uint8_t)(0x80 | b);
	}
	request(in, att, SSA_BYTES, 0x4000, 0x12345678);
	CHECK(ssa_parse(in, SSA_IN_BYTES, &req), "a well-formed request");
	CHECK(req.size == SSA_BYTES && req.mask == 0x4000 && req.id == 0x12345678 && req.attachments == in, "its fields");
	CHECK(!ssa_parse(in, SSA_IN_BYTES - 1, &req) && !ssa_parse(in, SSA_IN_BYTES + 8, &req) && !ssa_parse(NULL, SSA_IN_BYTES, &req),
	    "a struct of another length is refused");
	request(in, att, SSA_BYTES + 1, 0x4000, 1);
	CHECK(!ssa_parse(in, SSA_IN_BYTES, &req), "a size past the room is refused");
	request(in, att, ~0ull, 0x7fff, 1);
	CHECK(!ssa_parse(in, SSA_IN_BYTES, &req), "a huge size is refused");

	/* the depth-effect poster: Core Animation tags its straight surface 1, alone (mask 0x4000) */
	memset(att, 0, sizeof(att));
	att[SSA_PREMULTIPLIED_ALPHA] = SSA_ALPHA_STRAIGHT;
	memset(page, 0, sizeof(page));
	CHECK(ssa_reads_premultiplied(page), "an untagged page reads premultiplied");
	request(in, att, SSA_BYTES, 0x4000, 64);
	CHECK(ssa_parse(in, SSA_IN_BYTES, &req), "the tag request");
	CHECK(ssa_apply(page, &req) == 0x4000, "the tag is stored");
	CHECK(!ssa_reads_premultiplied(page), "the reader then sees a straight surface");
	att[SSA_PREMULTIPLIED_ALPHA] = SSA_ALPHA_PREMULTIPLIED;
	request(in, att, SSA_BYTES, 0x4000, 64);
	ssa_parse(in, SSA_IN_BYTES, &req);
	CHECK(ssa_apply(page, &req) == 0x4000 && page[SSA_PREMULTIPLIED_ALPHA] == SSA_ALPHA_PREMULTIPLIED &&
	    ssa_reads_premultiplied(page), "tagged premultiplied again");

	/* every single field alone: only its bytes change, every other byte of the page stays */
	for (uint32_t i = 0; i < SSA_FIELDS; i++) {
		for (uint32_t b = 0; b < SSA_BYTES; b++) {
			att[b] = (uint8_t)(0x40 + b);
			page[b] = (uint8_t)(0xc0 ^ b);
		}
		request(in, att, SSA_BYTES, 1ull << i, 9);
		ssa_parse(in, SSA_IN_BYTES, &req);
		CHECK(ssa_apply(page, &req) == 1ull << i, "field %u stored", i);
		for (uint32_t b = 0; b < SSA_BYTES; b++) {
			uint8_t want = in_field(i, b) ? (uint8_t)(0x40 + b) : (uint8_t)(0xc0 ^ b);
			CHECK(page[b] == want, "field %u: page byte %#x is %#x, not %#x", i, b, page[b], want);
		}
	}

	/* the whole set (every bit) */
	for (uint32_t b = 0; b < SSA_BYTES; b++) {
		att[b] = (uint8_t)(0x11 * (b & 7) + b);
		page[b] = 0;
	}
	request(in, att, SSA_BYTES, 0x3fffff, 3);
	ssa_parse(in, SSA_IN_BYTES, &req);
	CHECK(ssa_apply(page, &req) == 0x3fffff, "all twenty-two stored");
	for (uint32_t b = 0; b < SSA_BYTES; b++) {
		int covered = 0;
		for (uint32_t i = 0; i < SSA_FIELDS; i++) {
			covered |= in_field(i, b);
		}
		CHECK(page[b] == (covered ? att[b] : 0), "byte %#x after the whole set", b);
	}

	/* bits above 21 store nothing; a field the size cuts is not stored, even in part */
	memset(page, 0, sizeof(page));
	memset(att, 0xee, sizeof(att));
	request(in, att, SSA_BYTES, ~0ull << SSA_FIELDS, 3);
	ssa_parse(in, SSA_IN_BYTES, &req);
	CHECK(ssa_apply(page, &req) == 0, "unknown bits store nothing");
	request(in, att, 0x50, 0x3fffff, 3);
	ssa_parse(in, SSA_IN_BYTES, &req);
	CHECK(ssa_apply(page, &req) == 0x7ff, "size 0x50: the fields below 0x40 only (0x%llx)", (unsigned long long)ssa_apply(page, &req));
	for (uint32_t b = 0x40; b < SSA_BYTES; b++) {
		CHECK(page[b] == 0, "byte %#x past a short size stays", b);
	}
	request(in, att, 0, 0x3fffff, 3);
	ssa_parse(in, SSA_IN_BYTES, &req);
	memset(page, 0, sizeof(page));
	CHECK(ssa_apply(page, &req) == 0 && page[0] == 0, "size 0 stores nothing");

	/* taken away (trap 9's mask): each field alone, its bytes are zeros and every other byte stays */
	for (uint32_t i = 0; i < SSA_FIELDS; i++) {
		memset(page, 0xa5, sizeof(page));
		CHECK(ssa_clear(page, 1ull << i) == 1ull << i, "field %u cleared", i);
		for (uint32_t b = 0; b < SSA_BYTES; b++) {
			CHECK(page[b] == (in_field(i, b) ? 0 : 0xa5), "field %u cleared: page byte %#x is %#x", i, b, page[b]);
		}
	}
	/* no field, and bits that name none, clear nothing; the whole mask (trap 8) clears every field and no other byte */
	memset(page, 0xa5, sizeof(page));
	CHECK(ssa_clear(page, 0) == 0 && ssa_clear(page, ~0ull << SSA_FIELDS) == 0, "no field named");
	for (uint32_t b = 0; b < SSA_BYTES; b++) {
		CHECK(page[b] == 0xa5, "byte %#x after a mask that names no field", b);
	}
	CHECK(ssa_clear(page, SSA_ALL_FIELDS) == 0x3fffff, "all twenty-two cleared");
	for (uint32_t b = 0; b < SSA_BYTES; b++) {
		int covered = 0;
		for (uint32_t i = 0; i < SSA_FIELDS; i++) {
			covered |= in_field(i, b);
		}
		CHECK(page[b] == (covered ? 0 : 0xa5), "byte %#x after the whole set was cleared", b);
	}

	if (failures) {
		printf("sweetsurf_attach_test: %d FAILED\n", failures);
		return 1;
	}
	printf("sweetsurf_attach_test: OK\n");
	return 0;
}
