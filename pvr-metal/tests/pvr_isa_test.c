/* SPDX-License-Identifier: MIT-0 */
/* compiler/isa: measured instructions made and read again, random words and fields, and what must be refused. Run by
 * tests/pvr-isa-test.sh. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pvr_isa.h"

static const struct {
	enum pvr_kind kind;
	unsigned n;
	uint32_t words[PVR_ISA_WORDS];
	struct { enum pvr_field field; uint32_t value; } set[PVR_FIELDS];
} vectors[] = {
#include "pvr_isa_vectors.h"
};

static unsigned checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; printf("pvr_isa_test: FAILED line %d: %s\n", __LINE__, #x); } } while (0)

static uint32_t
dice(void)
{
	static uint64_t s = 0x9e3779b97f4a7c15ull;
	s ^= s << 13; s ^= s >> 7; s ^= s << 17;
	return (uint32_t)(s >> 16);
}

static struct pvr_instruction
vector(unsigned i)
{
	struct pvr_instruction in;
	memset(&in, 0, sizeof(in));
	in.kind = vectors[i].kind;
	for (unsigned k = 0; k < PVR_FIELDS && vectors[i].set[k].value != 0; k++) {
		in.field[vectors[i].set[k].field] = vectors[i].set[k].value;
	}
	return in;
}

static bool
nothing_written(const struct pvr_instruction *in)
{
	uint32_t w[4] = { 1, 2, 3, 4 };
	return pvr_isa_encode(in, w) == 0 && w[0] == 1 && w[1] == 2 && w[2] == 3 && w[3] == 4;
}

static void
test_vectors(void)
{
	for (unsigned i = 0; i < sizeof(vectors) / sizeof(vectors[0]); i++) {
		const struct pvr_instruction in = vector(i);
		struct pvr_instruction out;
		uint32_t w[PVR_ISA_WORDS];
		const unsigned n = pvr_isa_encode(&in, w);
		checks++;
		if (n != vectors[i].n || memcmp(w, vectors[i].words, n * sizeof(w[0])) != 0) {
			failed++;
			printf("pvr_isa_test: FAILED: instruction %u of the vectors is made wrong\n", i);
		}
		memset(&out, 0xff, sizeof(out));
		CHECK(pvr_isa_decode(vectors[i].words, vectors[i].n, &out) == vectors[i].n && memcmp(&in, &out, sizeof(in)) == 0);
		/* cut short: nothing is read past the end, where there is memory that must not be */
		{
			uint32_t *cut = malloc(n > 1 ? (n - 1) * sizeof(w[0]) : 1);
			memcpy(cut, vectors[i].words, (n > 1 ? n - 1 : 0) * sizeof(w[0]));
			CHECK(pvr_isa_decode(cut, n > 1 ? n - 1 : 0, &out) == 0);
			free(cut);
		}
	}
}

/* `n` words at random, or a known instruction with a few bits turned over: read or not, never wrongly */
static void
test_random(void)
{
	unsigned read = 0, wrong = 0;
	for (unsigned i = 0; i < 80000; i++) {
		uint32_t w[PVR_ISA_WORDS] = { 0 }, again[PVR_ISA_WORDS];
		struct pvr_instruction in;
		unsigned n;
		if (i & 1) {
			const unsigned v = dice() % (sizeof(vectors) / sizeof(vectors[0]));
			memcpy(w, vectors[v].words, vectors[v].n * sizeof(w[0]));
			for (unsigned k = dice() % 4; k > 0; k--) {
				w[dice() % 4] ^= 1u << dice() % 32;
			}
		} else {
			for (unsigned k = 0; k < PVR_ISA_WORDS; k++) {
				w[k] = dice();
			}
		}
		n = pvr_isa_decode(w, PVR_ISA_WORDS, &in);
		if (n != 0) {
			read++;
			wrong += pvr_isa_encode(&in, again) != n || memcmp(again, w, n * sizeof(w[0])) != 0;
		}
	}
	CHECK(wrong == 0 && read > 10000);
}

static void
test_refused(void)
{
	struct pvr_instruction in = { .kind = PVR_FLOAT };
	uint32_t w[PVR_ISA_WORDS];

	/* temp 200 = temp 1 * temp 2 + temp 3 */
	in.field[PVR_WHEN] = 1;
	in.field[PVR_DST_BANK] = in.field[PVR_S0_BANK] = in.field[PVR_S1_BANK] = in.field[PVR_S2_BANK] = PVR_BANK_TEMP;
	in.field[PVR_DST] = 200; in.field[PVR_S0] = 1; in.field[PVR_S1] = 2; in.field[PVR_S2] = 3;
	in.field[PVR_DST_FMT] = in.field[PVR_S0_FMT] = in.field[PVR_S1_FMT] = in.field[PVR_S2_FMT] = 2;
	CHECK(pvr_isa_encode(&in, w) != 0);
	{ struct pvr_instruction b = in; b.field[PVR_DST] = 256; CHECK(nothing_written(&b)); }
	/* the registers a bank has */
	{ struct pvr_instruction b = in; b.field[PVR_DST_BANK] = PVR_BANK_LOCAL; b.field[PVR_DST] = 16; CHECK(nothing_written(&b)); }
	{ struct pvr_instruction b = in; b.field[PVR_DST_BANK] = PVR_BANK_LOCAL; b.field[PVR_DST] = 15; CHECK(pvr_isa_encode(&b, w) != 0); }
	{ struct pvr_instruction b = in; b.field[PVR_S1_BANK] = PVR_BANK_SHARED; b.field[PVR_S1] = 511; CHECK(pvr_isa_encode(&b, w) != 0); }
	{ struct pvr_instruction b = in; b.field[PVR_S1_BANK] = PVR_BANK_INPUT; b.field[PVR_S1] = 128; CHECK(nothing_written(&b)); }
	/* a bank there is none of, a field of another kind, a value too large, no such kind */
	{ struct pvr_instruction b = in; b.field[PVR_S0_BANK] = 3; CHECK(nothing_written(&b)); }
	{ struct pvr_instruction b = in; b.field[PVR_BYTES] = 4; CHECK(nothing_written(&b)); }
	{ struct pvr_instruction b = in; b.field[PVR_SAT] = 2; CHECK(nothing_written(&b)); }
	{ struct pvr_instruction b = in; b.kind = PVR_KINDS; CHECK(nothing_written(&b)); }
	CHECK(pvr_isa_has(PVR_MEMORY, PVR_BYTES) && !pvr_isa_has(PVR_FLOAT, PVR_BYTES) && !pvr_isa_has(PVR_KINDS, PVR_WHEN));
	CHECK(pvr_isa_has(PVR_FLOAT, PVR_DST_BANK) && pvr_isa_has(PVR_BITS, PVR_LUT));
	/* no end in sight */
	{ const uint32_t open[5] = { 0, 0, 0, 0, 0x80000000u }; struct pvr_instruction b; CHECK(pvr_isa_decode(open, 5, &b) == 0 && pvr_isa_decode(open, 0, &b) == 0); }
}

int
main(void)
{
	test_vectors();
	test_random();
	test_refused();
	printf("pvr_isa_test: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
