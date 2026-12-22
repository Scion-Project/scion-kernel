/* SPDX-License-Identifier: MIT-0 */
/*
 * The simulated PowerVR shader instance (compiler/sim) and the makers of whole instructions (compiler/isa/pvr_make.h):
 * small shaders put together here, their answers against the same sums done in C, and what has to stop a run.
 */
#include "pvr_constants.h"
#include "pvr_make.h"
#include "pvr_sim_parts.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks;

#define CHECK(c) do { \
	checks++; \
	if (!(c)) { \
		fprintf(stderr, "pvr_sim_test: line %d: %s\n", __LINE__, #c); \
		exit(1); \
	} \
} while (0)

#define MEMORY_AT       0x81fffffff0ull /* the lower word runs over within it */
#define MEMORY_WORDS    16u

static uint32_t memory_words[MEMORY_WORDS];
static struct pvr_sim sim;
static uint32_t program[512];
static unsigned program_words;

static bool
memory_read(void *owner, uint64_t address, void *out, unsigned bytes)
{
	if (address < MEMORY_AT || address - MEMORY_AT + bytes > sizeof(memory_words)) {
		return false;
	}
	memcpy(out, (char *)owner + (address - MEMORY_AT), bytes);
	return true;
}

static bool
memory_write(void *owner, uint64_t address, const void *in, unsigned bytes)
{
	if (address < MEMORY_AT || address - MEMORY_AT + bytes > sizeof(memory_words)) {
		return false;
	}
	memcpy((char *)owner + (address - MEMORY_AT), in, bytes);
	return true;
}

static struct pvr_register temp(uint32_t i) { return pvr_register(PVR_BANK_TEMP, i); }
static struct pvr_register local(uint32_t i) { return pvr_register(PVR_BANK_LOCAL, i); }
static struct pvr_register chain(uint32_t i) { return pvr_register(PVR_BANK_CHAIN, i); }
static struct pvr_register shared(uint32_t i) { return pvr_register(PVR_BANK_SHARED, i); }

static struct pvr_register
number(uint32_t value)
{
	uint32_t index;

	CHECK(pvr_constant_find(value, &index));
	return pvr_register(PVR_BANK_CONSTANT, index);
}

static uint32_t bits(float f) { uint32_t w; memcpy(&w, &f, 4); return w; }

/* an empty program, the address of the memory in shared 0 and 1, `n` temporaries filled */
static void
start(unsigned n, const uint32_t *values)
{
	sim.memory = (struct pvr_sim_memory){ memory_words, memory_read, memory_write };
	pvr_sim_reset(&sim);
	pvr_sim_give(&sim.shared[0], (uint32_t)MEMORY_AT);
	pvr_sim_give(&sim.shared[1], (uint32_t)(MEMORY_AT >> 32));
	for (unsigned i = 0; i < n; i++) {
		pvr_sim_give(&sim.temp[i], values[i]);
	}
	program_words = 0;
}

static void
put(struct pvr_instruction in)
{
	unsigned n = pvr_isa_encode(&in, program + program_words);

	CHECK(n != 0);
	program_words += n;
}

static void
put_with(struct pvr_instruction in, uint32_t issue, uint32_t fine, uint32_t sync)
{
	in.field[PVR_ISSUE] = issue;
	in.field[PVR_WAIT_FINE] = fine;
	in.field[PVR_WAIT_SYNC] = sync;
	put(in);
}

static void
end(uint32_t sync)
{
	struct pvr_instruction in = pvr_make_flow(PVR_FLOW_END);

	in.field[PVR_WAIT_SYNC] = sync;
	put(in);
}

static bool
run(void)
{
	return pvr_sim_run(&sim, program, program_words);
}

static void
stops(const char *why)
{
	bool good = run();

	if (good || strstr(sim.wrong, why) == NULL) {
		fprintf(stderr, "pvr_sim_test: not stopped with \"%s\" but \"%s\"\n", why, good ? "nothing" : sim.wrong);
		exit(1);
	}
	checks++;
}

/* one instruction that writes temporary 9 out of temporaries 0 to 3 */
static uint32_t
one(struct pvr_instruction in, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
	bool slow = in.kind == PVR_MATH || in.kind == PVR_CONVERT;

	start(4, (const uint32_t[4]){ a, b, c, d });
	put_with(in, slow ? PVR_ISSUE_FINE0 : PVR_ISSUE_SYNC0, slow ? 1 : 0, 0);
	end(1);
	if (!run()) {
		fprintf(stderr, "pvr_sim_test: stopped: %s\n", sim.wrong);
		exit(1);
	}
	CHECK(sim.temp[9].there);
	return sim.temp[9].value;
}

/* the result goes by a chain or a local, and by a move to temporary 9 */
static uint32_t
through(struct pvr_register by, struct pvr_instruction in, uint32_t a, uint32_t b)
{
	start(2, (const uint32_t[2]){ a, b });
	put(in);
	put_with(pvr_make_move(temp(9), by), PVR_ISSUE_SYNC0, 0, 0);
	end(1);
	CHECK(run());
	return sim.temp[9].value;
}

static const float some_floats[] = { 0.0f, -0.0f, 1.0f, -1.5f, 2.5f, 3.75f, -100.25f, 1e20f, INFINITY };
static const uint32_t some_numbers[] = { 0, 1, 2, 7, 31, 0x7f, 0x80, 0xff00, 0x7fffffff, 0x80000000, 0x80000001, 0xfffffff0, 0xffffffff, 0x12345678 };

#define EACH(i, list) (unsigned i = 0; i < sizeof(list) / sizeof(list[0]); i++)

static void
test_floats(void)
{
	struct pvr_instruction in;

	for EACH(i, some_floats) {
		for EACH(j, some_floats) {
			float x = some_floats[i], y = some_floats[j], z = 0.75f;
			uint32_t a = bits(x), b = bits(y), c = bits(z);

			if (!isnan(x * y)) {
				CHECK(one(pvr_make_float(PVR_FLOAT_MAD, temp(9), temp(0), temp(1), temp(2)), a, b, c, 0) == bits(fmaf(x, y, z)));
				CHECK(one(pvr_make_float(PVR_FLOAT_MUL, temp(9), temp(0), temp(1), PVR_ZERO), a, b, c, 0) == bits(x * y));
			}
			CHECK(one(pvr_make_float(PVR_FLOAT_ADD, temp(9), temp(0), PVR_ZERO, temp(1)), a, b, c, 0) == bits(x + y));
			CHECK(one(pvr_make_float_least(temp(9), temp(0), temp(1)), a, b, c, 0) << 1 == bits(x < y ? x : y) << 1);
			CHECK(one(pvr_make_float_most(temp(9), temp(0), temp(1)), a, b, c, 0) << 1 == bits(x > y ? x : y) << 1);
			for (enum pvr_float_compare how = PVR_FLOAT_NE; how <= PVR_FLOAT_LT; how++) {
				bool is = how == PVR_FLOAT_NE ? x != y : how == PVR_FLOAT_EQ ? x == y : how == PVR_FLOAT_GT ? x > y :
				    how == PVR_FLOAT_GE ? x >= y : how == PVR_FLOAT_LE ? x <= y : how == PVR_FLOAT_LT ? x < y :
				    how == PVR_FLOAT_INF ? isinf(x) || isinf(y) : false;

				start(4, (const uint32_t[4]){ a, b, 5, 6 });
				put(pvr_make_float_compare(how, temp(0), temp(1)));
				put_with(pvr_make_choice(temp(9), temp(2), temp(3)), PVR_ISSUE_SYNC1, 0, 0);
				end(2);
				CHECK(run() && sim.temp[9].value == (is ? 5u : 6u));
			}
		}
	}
	/* a move and a choice leave the bits alone, also of what is no number */
	CHECK(one(pvr_make_move(temp(9), temp(0)), 0x7f800123, 0, 0, 0) == 0x7f800123);
	/* made positive, turned round, rounded down, in this order */
	in = pvr_make_move(temp(9), temp(0));
	in.field[PVR_S2_ABS] = in.field[PVR_S2_NEG] = in.field[PVR_S2_FLOOR] = 1;
	CHECK(one(in, bits(-2.25f), 0, 0, 0) == bits(-3.0f) && one(in, bits(2.25f), 0, 0, 0) == bits(-3.0f));
	in = pvr_make_float(PVR_FLOAT_FRACT, temp(9), temp(0), PVR_ZERO, PVR_ZERO);
	CHECK(one(in, bits(-1.25f), 0, 0, 0) == bits(0.75f));
	in = pvr_make_float(PVR_FLOAT_ADD, temp(9), temp(0), PVR_ZERO, temp(1));
	in.field[PVR_S0_NEG] = 1;
	CHECK(one(in, bits(1.0f), bits(3.5f), 0, 0) == bits(2.5f));
	in.field[PVR_SAT] = 1;
	CHECK(one(in, bits(1.0f), bits(3.5f), 0, 0) == bits(1.0f) && one(in, bits(4.0f), bits(3.5f), 0, 0) == 0);
	CHECK(one(in, bits(1.0f), bits(1.25f), 0, 0) == bits(0.25f) && one(in, bits(INFINITY), bits(INFINITY), 0, 0) == 0);
	/* halves of a register, one after the other: 1.5 and -2 */
	start(2, (const uint32_t[2]){ bits(1.5f), bits(-2.0f) });
	in = pvr_make_move(temp(9), temp(0));
	in.field[PVR_DST_FMT] = PVR_FORMAT_HALF;
	put(in);
	in = pvr_make_move(temp(9), temp(1));
	in.field[PVR_DST_FMT] = PVR_FORMAT_HIGH_HALF;
	put_with(in, PVR_ISSUE_SYNC0, 0, 0);
	end(1);
	CHECK(run() && sim.temp[9].value == 0xc0003e00);
	in = pvr_make_move(temp(9), temp(0));
	in.field[PVR_S2_FMT] = PVR_FORMAT_HALF;
	CHECK(one(in, 0xc0003e00, 0, 0, 0) == bits(1.5f) && one(in, 0x0001, 0, 0, 0) == bits(0x1p-24f) && one(in, 0x7c00, 0, 0, 0) == bits(INFINITY));
	in.field[PVR_S2_FMT] = PVR_FORMAT_HIGH_HALF;
	CHECK(one(in, 0xc0003e00, 0, 0, 0) == bits(-2.0f));
	in = pvr_make_move(temp(9), temp(0));
	in.field[PVR_DST_FMT] = PVR_FORMAT_HALF;
	CHECK(one(in, bits(65519.0f), 0, 0, 0) == 0x7bff && one(in, bits(65520.0f), 0, 0, 0) == 0x7c00);
	CHECK(one(in, bits(0x1p-24f), 0, 0, 0) == 1 && one(in, bits(-0.33325195f), 0, 0, 0) == 0xb555 && one(in, bits(0.99999f), 0, 0, 0) == 0x3c00);
	/* the chain gets an operand as it was before anything was done to it */
	for (uint32_t which = 0; which < 3; which++) {
		in = pvr_make_float(PVR_FLOAT_MAD, local(0), temp(0), temp(1), temp(0));
		in.field[PVR_S0_NEG] = in.field[PVR_S2_ABS] = 1;
		in.field[PVR_CHAIN_BANK] = PVR_BANK_CHAIN;
		in.field[PVR_CHAIN] = 5;
		in.field[PVR_CHAIN_OP] = which;
		CHECK(through(chain(5), in, bits(-4.0f), bits(8.0f)) == bits(which == 1 ? 8.0f : -4.0f));
		CHECK(sim.local[0].value == bits(36.0f));
	}
}

static bool
compares(enum pvr_compare how, bool with_sign, uint32_t a, uint32_t b)
{
	int64_t x = with_sign ? (int32_t)a : (int64_t)a, y = with_sign ? (int32_t)b : (int64_t)b;

	switch (how) {
	case PVR_COMPARE_ZERO: return x == 0;
	case PVR_COMPARE_GT_ZERO: return x > 0;
	case PVR_COMPARE_GE_ZERO: return x >= 0;
	case PVR_COMPARE_EQ: return x == y;
	case PVR_COMPARE_GT: return x > y;
	case PVR_COMPARE_GE: return x >= y;
	case PVR_COMPARE_NE: return x != y;
	case PVR_COMPARE_LT: return x < y;
	default: return x <= y;
	}
}

static void
test_numbers(void)
{
	struct pvr_instruction in;

	for EACH(i, some_numbers) {
		for EACH(j, some_numbers) {
			uint32_t a = some_numbers[i], b = some_numbers[j], c = 0x01020304;

			CHECK(one(pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, temp(9), temp(0), temp(1), PVR_ZERO), a, b, c, 0) == a + b);
			CHECK(one(pvr_make_integer(PVR_INTEGER_MUL, PVR_TYPE_U32, temp(9), temp(0), PVR_ZERO, temp(1)), a, b, c, 0) == a * b);
			CHECK(one(pvr_make_integer(PVR_INTEGER_MAD, PVR_TYPE_S32, temp(9), temp(0), temp(2), temp(1)), a, b, c, 0) == a * b + c);
			CHECK(through(chain(2), pvr_make_product_top(PVR_TYPE_U32, chain(2), temp(0), temp(1)), a, b) == (uint32_t)((uint64_t)a * b >> 32));
			CHECK(through(local(2), pvr_make_product_top(PVR_TYPE_S32, local(2), temp(0), temp(1)), a, b) ==
			    (uint32_t)((uint64_t)((int64_t)(int32_t)a * (int32_t)b) >> 32));
			for (enum pvr_compare how = PVR_COMPARE_ZERO; how <= PVR_COMPARE_LE; how++) {
				for (enum pvr_type type = PVR_TYPE_U32; type <= PVR_TYPE_S32; type++) {
					bool is = compares(how, type == PVR_TYPE_S32, a, b);

					start(4, (const uint32_t[4]){ a, b, 5, 6 });
					put(pvr_make_move(local(4), temp(1)));
					put_with(pvr_make_integer_choice(how, type, temp(9), temp(0), local(4), temp(2), temp(3)), PVR_ISSUE_SYNC0, 0, 0);
					put_with(pvr_make_integer_compare(how, type, temp(0), temp(1)), PVR_ISSUE_SYNC1, 0, 1);
					in = pvr_make_move(temp(8), temp(2));
					in.field[PVR_WHEN] = PVR_IF_SET;
					put_with(in, PVR_ISSUE_NONE, 0, 2);
					in = pvr_make_move(temp(8), temp(3));
					in.field[PVR_WHEN] = PVR_IF_CLEAR;
					put_with(in, PVR_ISSUE_SYNC0, 0, 0);
					end(1);
					CHECK(run() && sim.temp[9].value == (is ? 5u : 6u) && sim.temp[8].value == sim.temp[9].value);
				}
			}
			/* a 64-bit sum, its upper word where the caller wants it */
			start(3, (const uint32_t[3]){ a, 0x80, b });
			put(pvr_make_move(local(0), temp(1)));
			put_with(pvr_make_wide_sum(temp(9), chain(1), temp(0), local(0), PVR_TYPE_S32, temp(2)), PVR_ISSUE_SYNC0, 0, 0);
			put_with(pvr_make_move(temp(10), chain(1)), PVR_ISSUE_SYNC0, 0, 1);
			end(1);
			CHECK(run() && ((uint64_t)sim.temp[10].value << 32 | sim.temp[9].value) == (0x8000000000ull | a) + (uint64_t)(int64_t)(int32_t)b);
		}
	}
	/* a sum that is compared: the choice is between the operands */
	in = pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_S32, temp(9), temp(0), temp(1), temp(2));
	in.field[PVR_S3_ON] = in.field[PVR_CMP_ON] = 1;
	in.field[PVR_S3_TYPE] = PVR_TYPE_S32;
	in.field[PVR_CMP] = PVR_COMPARE_LT;
	in.field[PVR_IF_TRUE] = 2;
	in.field[PVR_IF_FALSE] = 3;
	CHECK(one(in, 3, (uint32_t)-5, 77, 0) == 77 && one(in, 5, 3, 77, 0) == 0);
	/* made positive, then turned round; bytes and halves of a word */
	in = pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_S32, temp(9), temp(0), temp(1), PVR_ZERO);
	in.field[PVR_S0_ABS] = in.field[PVR_S1_NEG] = 1;
	CHECK(one(in, (uint32_t)-5, 3, 0, 0) == 2);
	in.field[PVR_S0_NEG] = 1;
	CHECK(one(in, (uint32_t)-5, 3, 0, 0) == (uint32_t)-8);
	in = pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, temp(9), temp(0), temp(1), PVR_ZERO);
	in.field[PVR_S0_TYPE] = PVR_TYPE_U8;
	in.field[PVR_S0_PART] = 2;
	in.field[PVR_S1_TYPE] = PVR_TYPE_S16;
	in.field[PVR_S1_PART] = 1;
	CHECK(one(in, 0x01ff0203, 0xfffe0000, 0, 0) == 0xfd);
}

static uint32_t
reversed(uint32_t v)
{
	uint32_t r = 0;

	for (unsigned i = 0; i < 32; i++) {
		r = r << 1 | (v >> i & 1u);
	}
	return r;
}

static void
test_bits(void)
{
	struct pvr_instruction in;

	for EACH(i, some_numbers) {
		uint32_t a = some_numbers[i];

		for (uint32_t by = 0; by < 32; by++) {
			CHECK(one(pvr_make_shift_left(temp(9), temp(0), temp(1)), a, by, 0, 0) == a << by);
			CHECK(one(pvr_make_shift_right(PVR_SHIFT_RIGHT, temp(9), temp(0), temp(1)), a, by, 0, 0) == a >> by);
			CHECK(one(pvr_make_shift_right(PVR_SHIFT_RIGHT_SIGNED, temp(9), temp(0), temp(1)), a, by, 0, 0) == (uint32_t)((int32_t)a >> by));
			CHECK(one(pvr_make_mask(temp(9), temp(1)), a, by, 0, 0) == (1u << by) - 1u);
			for (uint32_t width = 1; width < 32 && by + width <= 32; width++) {
				CHECK(one(pvr_make_extract(false, temp(9), temp(0), temp(1), temp(2)), a, by, width, 0) == (a >> by & ((1u << width) - 1u)));
				CHECK(one(pvr_make_extract(true, temp(9), temp(0), temp(1), temp(2)), a, by, width, 0) ==
				    (uint32_t)((int32_t)(a << (32 - by - width)) >> (32 - width)));
			}
		}
		CHECK(one(pvr_make_shift_right(PVR_SHIFT_RIGHT_SIGNED_HALF, temp(9), temp(0), PVR_ZERO), a, 0, 0, 0) == (uint32_t)(int32_t)(int16_t)a);
		CHECK(one(pvr_make_reverse(temp(9), temp(0)), a, 0, 0, 0) == reversed(a));
		CHECK(through(chain(0), pvr_make_count(PVR_COUNT_SET, false, chain(0), temp(0)), a, 0) == (uint32_t)__builtin_popcount(a));
		CHECK(through(chain(3), pvr_make_count(PVR_COUNT_TOP, false, chain(3), temp(0)), a, 0) == (a == 0 ? UINT32_MAX : 31u - (uint32_t)__builtin_clz(a)));
		CHECK(through(local(1), pvr_make_count(PVR_COUNT_ABOVE, false, local(1), temp(0)), a, 0) == (a == 0 ? UINT32_MAX : (uint32_t)__builtin_clz(a)));
		CHECK(through(chain(0), pvr_make_count(PVR_COUNT_ABOVE, true, chain(0), temp(0)), a, 0) == (a == 0 ? UINT32_MAX : (uint32_t)__builtin_ctz(a)));
		for EACH(j, some_numbers) {
			uint32_t b = some_numbers[j], c = 0x0ff0a5c3;

			CHECK(one(pvr_make_logic(PVR_LOGIC_A & PVR_LOGIC_B, temp(9), temp(0), temp(1), PVR_ZERO), a, b, c, 0) == (a & b));
			CHECK(one(pvr_make_logic((PVR_LOGIC_A | PVR_LOGIC_B) ^ PVR_LOGIC_C, temp(9), temp(0), temp(1), temp(2)), a, b, c, 0) == ((a | b) ^ c));
			CHECK(one(pvr_make_logic((PVR_LOGIC_A & PVR_LOGIC_C) | (PVR_LOGIC_B & ~PVR_LOGIC_C & 0xffff), temp(9), temp(0), temp(1), temp(2)),
			    a, b, c, 0) == ((a & c) | (b & ~c)));
			/* the condition: nothing is left */
			start(2, (const uint32_t[2]){ a, b });
			in = pvr_make_logic(PVR_LOGIC_A & PVR_LOGIC_B, PVR_NOWHERE, temp(0), temp(1), PVR_ZERO);
			in.field[PVR_X30] = in.field[PVR_PRED] = 1;
			put_with(in, PVR_ISSUE_SYNC0, 0, 0);
			put_with(pvr_make_choice(temp(9), number(1), number(2)), PVR_ISSUE_SYNC0, 0, 1);
			end(1);
			CHECK(run() && sim.temp[9].value == ((a & b) == 0 ? 1u : 2u));
		}
	}
	/* a field put into a word: its width and place are bytes of one operand, and the fourth input is that operand */
	in = pvr_make_logic((PVR_LOGIC_A & PVR_LOGIC_B) | (PVR_LOGIC_C & ~PVR_LOGIC_A & 0xffff), temp(9), temp(0), temp(1), temp(2));
	in.field[PVR_NO_MASK] = 0;
	in.field[PVR_MASK_WIDTH] = PVR_BITS_S0 | 3;
	in.field[PVR_MASK_PLACE] = PVR_BITS_S0 | 1;
	in.field[PVR_LEFT_BY] = PVR_BITS_S0 | 1;
	in.field[PVR_LANE1_HOW] = PVR_LANE1_LEFT;
	CHECK(one(in, 0x09000400, 0xabcd1234, 0xffffffff, 0) == ((0x1234u << 4 & 0x1ff0u) | 0xffffe00fu));
	in = pvr_make_logic(0xff00, temp(9), temp(3), temp(1), temp(2));
	CHECK(one(in, 1, 2, 3, 0xcafe) == 0xcafe);
	in = pvr_make_logic(PVR_LOGIC_C, temp(9), temp(0), temp(1), temp(2));
	in.field[PVR_LANE2_S3] = 1;
	in.field[PVR_S3_BANK] = PVR_BANK_LOCAL;
	start(3, (const uint32_t[3]){ 1, 2, 3 });
	put(pvr_make_move(local(0), number(8)));
	put_with(in, PVR_ISSUE_SYNC0, 0, 0);
	end(1);
	CHECK(run() && sim.temp[9].value == 8);
}

static void
test_slow(void)
{
	static const struct { enum pvr_conversion how; uint32_t from, to; } words[] = {
		{ PVR_FLOAT_TO_S32, 0xc2c80000, (uint32_t)-100 }, { PVR_FLOAT_TO_S32, 0x7f800000, 0x7fffffff }, { PVR_FLOAT_TO_S32, 0xff800000, 0x80000000 },
		{ PVR_FLOAT_TO_S32, 0x3fffffff, 1 }, { PVR_FLOAT_TO_S32, 0x7fc00000, 0 }, { PVR_FLOAT_TO_U32, 0x4f000000, 0x80000000 },
		{ PVR_FLOAT_TO_U32, 0xbf800000, 0 }, { PVR_FLOAT_TO_U32, 0x7f800000, 0xffffffff }, { PVR_S32_TO_FLOAT, (uint32_t)-3, 0xc0400000 },
		{ PVR_U32_TO_FLOAT, 0xffffffff, 0x4f800000 }, { PVR_U8_TO_FLOAT, 0x1ff, 0x437f0000 }, { PVR_S8_TO_FLOAT, 0x1ff, 0xbf800000 },
		{ PVR_U16_TO_FLOAT, 0x1ffff, 0x477fff00 },
	};
	struct pvr_instruction in;

	for EACH(i, words) {
		CHECK(one(pvr_make_convert(words[i].how, 1, temp(9), temp(0)), words[i].from, 0, 0, 0) == words[i].to);
	}
	CHECK(one(pvr_make_convert(PVR_FLOAT_TO_UNORM8, 4, temp(9), temp(0)), bits(1.0f), bits(0.5f), bits(-1.0f), bits(2.0f)) == 0xff0080ff);
	CHECK(one(pvr_make_convert(PVR_FLOAT_TO_SNORM16, 2, temp(9), temp(0)), bits(-1.0f), bits(0.25f), 0, 0) == 0x20008001);
	CHECK(one(pvr_make_convert(PVR_FLOAT_TO_UNORM16, 2, temp(9), temp(0)), bits(1.0f), bits(0.25f), 0, 0) == 0x4000ffff);
	CHECK(one(pvr_make_convert(PVR_UNORM8_TO_FLOAT, 4, temp(9), temp(0)), 0xff330080, 0, 0, 0) == bits(128.0f / 255.0f));
	CHECK(sim.temp[10].value == 0 && sim.temp[11].value == bits(51.0f / 255.0f) && sim.temp[12].value == bits(1.0f));
	CHECK(one(pvr_make_math(PVR_MATH_RCP, temp(9), temp(0)), bits(4.0f), 0, 0, 0) == bits(0.25f));
	CHECK(one(pvr_make_math(PVR_MATH_RSQRT, temp(9), temp(0)), bits(4.0f), 0, 0, 0) == bits(0.5f));
	CHECK(one(pvr_make_math(PVR_MATH_LOG2, temp(9), temp(0)), bits(8.0f), 0, 0, 0) == bits(3.0f));
	CHECK(one(pvr_make_math(PVR_MATH_EXP2, temp(9), temp(0)), bits(3.0f), 0, 0, 0) == bits(8.0f));
	CHECK(one(pvr_make_math(PVR_MATH_SIN, temp(9), temp(0)), bits(0.5f), 0, 0, 0) == bits(sinf(0.5f)));
	CHECK(one(pvr_make_math(PVR_MATH_COS, temp(9), temp(0)), bits(0.5f), 0, 0, 0) == bits(cosf(0.5f)));
	CHECK(one(pvr_make_math(PVR_MATH_ATAN, temp(9), temp(0)), bits(0.5f), 0, 0, 0) == bits(atanf(0.5f)));
	in = pvr_make_math(PVR_MATH_RSQRT, temp(9), temp(0));
	in.field[PVR_SRC_ABS] = 1;
	CHECK(one(in, bits(-4.0f), 0, 0, 0) == bits(0.5f));
}

static void
test_memory(void)
{
	struct pvr_instruction in;

	for (uint32_t i = 0; i < MEMORY_WORDS; i++) {
		memory_words[i] = 100 + i;
	}
	/* three words from word 5 on, behind the place where the lower half of the address runs over */
	start(1, (const uint32_t[1]){ 20 });
	put_with(pvr_make_load(3, temp(4), shared(0), temp(0)), PVR_ISSUE_FINE0, 1, 0);
	put_with(pvr_make_store(2, temp(5), shared(0), PVR_NOWHERE), PVR_ISSUE_SYNC0, 0, 0);
	end(1);
	CHECK(run() && sim.temp[4].value == 105 && sim.temp[6].value == 107);
	CHECK(memory_words[0] == 106 && memory_words[1] == 107 && memory_words[2] == 102);
	/* rows: two words each, twelve bytes apart, the first left out */
	start(0, NULL);
	in = pvr_make_load(2, temp(0), shared(0), PVR_NOWHERE);
	in.field[PVR_ROWS] = 2;
	in.field[PVR_STRIDE] = 12;
	in.field[PVR_SKIP] = 1;
	put_with(in, PVR_ISSUE_FINE2, 4, 0);
	end(0);
	CHECK(run() && sim.temp[0].value == 103 && sim.temp[1].value == 104 && sim.temp[2].value == 106 && sim.temp[3].value == 107 && !sim.temp[4].there);
	static const struct { enum pvr_atomic_op op; uint32_t with, looked_for, now; } atomics[] = {
		{ PVR_ATOMIC_ADD, 5, 0, 108 }, { PVR_ATOMIC_EXCHANGE, 5, 0, 5 }, { PVR_ATOMIC_UMIN, 5, 0, 5 }, { PVR_ATOMIC_UMIN, 500, 0, 103 },
		{ PVR_ATOMIC_AND, 6, 0, 6 }, { PVR_ATOMIC_COMPARE, 5, 103, 5 }, { PVR_ATOMIC_COMPARE, 5, 104, 103 },
		{ PVR_ATOMIC_UMAX, 0x80000000, 0, 0x80000000 }, { PVR_ATOMIC_SMAX, 0x80000000, 0, 103 }, { PVR_ATOMIC_SMIN, 0x80000000, 0, 0x80000000 },
		{ PVR_ATOMIC_SMIN, 104, 0, 103 }, { PVR_ATOMIC_OR, 0x18, 0, 0x7f }, { PVR_ATOMIC_XOR, 0x7, 0, 0x60 },
	};
	for EACH(i, atomics) {
		memory_words[3] = 103;
		start(3, (const uint32_t[3]){ atomics[i].with, atomics[i].looked_for, 12 });
		put_with(pvr_make_atomic(atomics[i].op, temp(9), temp(0), shared(0), temp(2)), PVR_ISSUE_FINE1, 2, 0);
		end(0);
		CHECK(run() && sim.temp[9].value == 103 && memory_words[3] == atomics[i].now);
	}
}

/* bytes and halves; what is above one in its register is left open, so nobody may count on it */
static void
test_narrow(void)
{
	struct pvr_instruction in;

	for (uint32_t bytes = 1; bytes <= 2; bytes++) {
		uint32_t mask = bytes == 1 ? 0xffu : 0xffffu;

		memory_words[1] = 0x89abcdef;
		memory_words[2] = 0;
		start(2, (const uint32_t[2]){ 6, 10 });
		in = pvr_make_load(1, temp(4), shared(0), temp(0));
		in.field[PVR_BYTES] = bytes;
		put_with(in, PVR_ISSUE_FINE0, 1, 0);
		in = pvr_make_store(1, temp(4), shared(0), temp(1));
		in.field[PVR_BYTES] = bytes;
		put_with(in, PVR_ISSUE_SYNC0, 0, 0);
		end(1);
		CHECK(run() && (sim.temp[4].value & mask) == (0x89abu & mask) && (sim.temp[4].value & ~mask) != 0);
		CHECK(memory_words[2] == (0x89abu & mask) << 16);
	}
}

/* the group: a shader stops where all of it meets and goes on from there; what the core knows of an instance */
static void
test_group(void)
{
	start(1, (const uint32_t[1]){ 7 });
	pvr_sim_give(&sim.special[PVR_SPECIAL_GROUP], 33);
	put_with(pvr_make_move(temp(1), temp(0)), PVR_ISSUE_SYNC0, 0, 0);
	put(pvr_make_flow(PVR_FLOW_GROUP));
	put(pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, temp(2), pvr_register(PVR_BANK_SPECIAL, PVR_SPECIAL_GROUP), PVR_ZERO, PVR_ZERO));
	end(0);
	CHECK(run() && sim.held && sim.temp[1].value == 7 && !sim.temp[2].there);
	CHECK(pvr_sim_go_on(&sim, program, program_words) && !sim.held && sim.temp[2].value == 33);
	start(1, (const uint32_t[1]){ 7 });
	put_with(pvr_make_store(1, temp(0), shared(0), PVR_NOWHERE), PVR_ISSUE_SYNC0, 0, 0);
	put(pvr_make_flow(PVR_FLOW_GROUP));
	end(0);
	stops("the group meets");
}

/* r = 0; for (q = 0; q != n; q++) r += words[q]; words[0] = r */
static void
test_loop(void)
{
	for (uint32_t n = 0; n < 5; n++) {
		struct pvr_instruction in;
		unsigned out, back;

		for (uint32_t i = 0; i < MEMORY_WORDS; i++) {
			memory_words[i] = 1u << i;
		}
		start(1, &n);
		put_with(pvr_make_integer_compare(PVR_COMPARE_GT_ZERO, PVR_TYPE_U32, temp(0), PVR_ZERO), PVR_ISSUE_SYNC0, 0, 0);
		put(pvr_make_move(temp(1), PVR_ZERO));
		put_with(pvr_make_move(temp(2), PVR_ZERO), PVR_ISSUE_SYNC1, 0, 0);
		out = program_words;
		put_with(pvr_make_branch(PVR_BRANCH_IF_CLEAR, 100), 0, 0, 3);
		back = program_words;
		put_with(pvr_make_integer(PVR_INTEGER_MUL, PVR_TYPE_U32, temp(3), temp(1), PVR_ZERO, number(4)), PVR_ISSUE_SYNC0, 0, 0);
		put_with(pvr_make_load(1, temp(4), shared(0), temp(3)), PVR_ISSUE_FINE0, 1, 1);
		put(pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, temp(2), temp(2), temp(4), PVR_ZERO));
		put_with(pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, temp(1), temp(1), number(1), PVR_ZERO), PVR_ISSUE_SYNC0, 0, 0);
		put_with(pvr_make_integer_compare(PVR_COMPARE_NE, PVR_TYPE_U32, temp(1), temp(0)), PVR_ISSUE_SYNC1, 0, 1);
		put_with(pvr_make_branch(PVR_BRANCH_IF_SET, (int32_t)back - (int32_t)program_words), 0, 0, 2);
		in = pvr_make_branch(PVR_BRANCH_IF_CLEAR, (int32_t)(program_words - out));
		in.field[PVR_WAIT_SYNC] = 3;
		CHECK(pvr_isa_encode(&in, program + out) == back - out);
		put_with(pvr_make_store(1, temp(2), shared(0), PVR_NOWHERE), PVR_ISSUE_SYNC0, 0, 0);
		/* over a word that is no instruction */
		out = program_words;
		put(pvr_make_branch(PVR_BRANCH_ALWAYS, 100));
		program[program_words++] = 0xffffffff;
		in = pvr_make_branch(PVR_BRANCH_ALWAYS, (int32_t)(program_words - out));
		CHECK(pvr_isa_encode(&in, program + out) == program_words - 1 - out);
		end(1);
		CHECK(run() && memory_words[0] == (1u << n) - 1u);
	}
}

/* what a compiler gets wrong */
static void
test_stops(void)
{
	static const uint32_t ones[4] = { 1, 1, 1, 1 };
	struct pvr_instruction in;

	start(1, ones);
	put(pvr_make_move(temp(9), temp(7)));
	stops("nothing was written to");
	start(1, ones);
	put(pvr_make_move(temp(1), temp(0)));
	put(pvr_make_move(temp(2), temp(1)));
	stops("before its result was waited for");
	CHECK(sim.at == 1 || sim.at == 2 || sim.at == 3);
	/* a wait on the other counter is none */
	start(1, ones);
	put_with(pvr_make_move(temp(1), temp(0)), PVR_ISSUE_SYNC0, 0, 0);
	put_with(pvr_make_move(temp(2), temp(1)), 0, 0, 2);
	stops("before its result was waited for");
	/* one that was told before the result was asked for is none either */
	start(1, ones);
	put_with(pvr_make_move(temp(1), temp(0)), PVR_ISSUE_SYNC0, 0, 0);
	put(pvr_make_move(temp(2), temp(0)));
	put_with(pvr_make_move(temp(3), temp(2)), 0, 0, 1);
	stops("before its result was waited for");
	/* but everything before the one that tells is through with it */
	start(1, ones);
	put(pvr_make_move(temp(1), temp(0)));
	put_with(pvr_make_move(temp(2), temp(0)), PVR_ISSUE_SYNC1, 0, 0);
	put_with(pvr_make_move(temp(3), temp(1)), 0, 0, 2);
	end(0);
	CHECK(run());
	/* a local from the slow unit is not handed on by itself */
	start(1, ones);
	put_with(pvr_make_math(PVR_MATH_RCP, local(0), temp(0)), PVR_ISSUE_FINE0, 0, 0);
	put(pvr_make_move(temp(1), local(0)));
	stops("before its result was waited for");
	start(1, ones);
	put_with(pvr_make_math(PVR_MATH_RCP, temp(1), temp(0)), PVR_ISSUE_FINE0, 0, 0);
	put(pvr_make_move(temp(1), temp(0)));
	stops("another result is on its way");
	start(1, ones);
	put_with(pvr_make_integer_compare(PVR_COMPARE_ZERO, PVR_TYPE_U32, temp(0), PVR_ZERO), PVR_ISSUE_SYNC0, 0, 0);
	put(pvr_make_choice(temp(1), temp(0), PVR_ZERO));
	stops("before it was waited for");
	start(1, ones);
	put(pvr_make_float_compare(PVR_FLOAT_EQ, temp(0), PVR_ZERO));
	put(pvr_make_branch(PVR_BRANCH_IF_SET, 2));
	stops("before it was waited for");
	start(1, ones);
	put(pvr_make_choice(temp(1), temp(0), PVR_ZERO));
	stops("nothing made");
	start(1, ones);
	put_with(pvr_make_store(1, temp(0), shared(0), PVR_NOWHERE), PVR_ISSUE_SYNC0, 0, 0);
	end(2);
	stops("nobody waited for");
	/* a store looks at its registers when it gets to them */
	start(1, ones);
	put(pvr_make_store(1, temp(0), shared(0), PVR_NOWHERE));
	put(pvr_make_move(temp(0), PVR_ZERO));
	stops("may not have read yet");
	start(1, ones);
	sim.temps = 4;
	put(pvr_make_move(temp(4), temp(0)));
	stops("there is no such register");
	sim.temps = 0;
	start(1, (const uint32_t[1]){ MEMORY_WORDS * 4 });
	put(pvr_make_load(1, temp(1), shared(0), temp(0)));
	stops("a load from memory that is not there");
	start(1, (const uint32_t[1]){ MEMORY_WORDS * 4 - 4 });
	put(pvr_make_store(2, shared(0), shared(0), temp(0)));
	stops("a store to memory that is not there");
	start(1, (const uint32_t[1]){ MEMORY_WORDS * 4 });
	put(pvr_make_atomic(PVR_ATOMIC_ADD, temp(1), temp(0), shared(0), temp(0)));
	stops("an atomic on memory that is not there");
	start(1, (const uint32_t[1]){ 2 });
	put(pvr_make_load(1, temp(1), shared(0), temp(0)));
	stops("not of whole words");
	start(1, ones);
	put(pvr_make_load(1, temp(1), temp(0), PVR_NOWHERE));
	stops("nothing was written to");
	start(1, ones);
	put(pvr_make_move(pvr_register(PVR_BANK_LOCAL, 1), pvr_register(PVR_BANK_CONSTANT, 2)));
	stops("a constant that is not known");
	start(1, ones);
	put_with(pvr_make_math(PVR_MATH_RCP, temp(1), temp(0)), PVR_ISSUE_SYNC0, 0, 0);
	stops("a slow instruction tells");
	start(1, ones);
	put_with(pvr_make_move(temp(1), temp(0)), PVR_ISSUE_FINE0, 0, 0);
	stops("an arithmetic instruction tells");
	start(1, ones);
	in = pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, temp(1), temp(0), temp(0), PVR_ZERO);
	in.field[PVR_WRITES] = 0;
	put(in);
	stops("a result is not kept");
	start(1, ones);
	in = pvr_make_float(3, temp(1), temp(0), temp(0), PVR_ZERO);
	put(in);
	stops("a float operation that is not known");
	start(1, ones);
	in = pvr_make_math(7, temp(1), temp(0));
	put(in);
	stops("a function that is not known");
	start(1, ones);
	put(pvr_make_convert(1, 1, temp(1), temp(0)));
	stops("a conversion that is not known");
	start(1, ones);
	in = pvr_make_move(temp(1), temp(0));
	in.field[PVR_WHEN] = 0;
	put(in);
	stops("a condition that is not known");
	start(1, ones);
	put(pvr_make_move(temp(1), temp(0)));
	stops("behind its last word");
	start(1, ones);
	program[program_words++] = 0xffffffff;
	stops("no instruction");
	start(1, ones);
	put(pvr_make_branch(PVR_BRANCH_ALWAYS, 0));
	sim.most = 1000;
	stops("does not end");
	sim.most = 0;
	/* an instruction that does not run writes nothing, and what it would have waited for still counts */
	start(1, ones);
	put_with(pvr_make_float_compare(PVR_FLOAT_NE, temp(0), temp(0)), PVR_ISSUE_SYNC0, 0, 0);
	in = pvr_make_move(temp(1), temp(0));
	in.field[PVR_WHEN] = PVR_IF_SET;
	put_with(in, 0, 0, 1);
	end(0);
	CHECK(run() && !sim.temp[1].there);
}

/* one field that says something nobody has found the meaning of, or something that makes no sense */
static void
wrong_with(struct pvr_instruction in, enum pvr_field field, uint32_t value, const char *why)
{
	static const uint32_t small[4] = { 1, 2, 3, 4 };

	start(4, small);
	in.field[field] = value;
	put(in);
	end(1);
	stops(why);
}

static void
test_fields(void)
{
	struct pvr_instruction logic = pvr_make_logic(PVR_LOGIC_A & PVR_LOGIC_B, temp(9), temp(0), temp(1), PVR_ZERO);
	struct pvr_instruction whole = pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, temp(9), temp(0), temp(1), PVR_ZERO);
	struct pvr_instruction load = pvr_make_load(1, temp(9), shared(0), PVR_NOWHERE);
	struct pvr_instruction change = pvr_make_convert(PVR_S32_TO_FLOAT, 1, temp(9), temp(0));
	struct pvr_instruction in;

	wrong_with(logic, PVR_X27, 1, "a logic instruction with a field");
	wrong_with(logic, PVR_X31, 1, "a logic instruction with a field");
	wrong_with(logic, PVR_X32, 1, "a logic instruction with a field");
	wrong_with(logic, PVR_X30, 1, "a logic instruction with a field");
	wrong_with(logic, PVR_LANE1, 1, "a logic instruction with a field");
	wrong_with(logic, PVR_MASK_PLACE, 1, "a logic instruction with a field");
	wrong_with(whole, PVR_X30, 1, "a whole-number instruction with a field");
	wrong_with(whole, PVR_X32, 1, "a whole-number instruction with a field");
	wrong_with(whole, PVR_CMP_ON, 2, "a whole-number instruction with a field");
	wrong_with(load, PVR_X7, 1, "a load or store with a field");
	wrong_with(load, PVR_X30, 1, "a load or store with a field");
	wrong_with(load, PVR_ROWS, 0, "not of whole words");
	wrong_with(change, PVR_X10, 1, "a conversion with a field");
	wrong_with(change, PVR_X22, 1, "a conversion with a field");
	wrong_with(change, PVR_N, 0, "a conversion with a field");
	wrong_with(change, PVR_N, 5, "a conversion with a field");
	wrong_with(change, PVR_N, 2, "of more than one number");
	wrong_with(pvr_make_convert(PVR_FLOAT_TO_UNORM16, 1, temp(9), temp(0)), PVR_N, 3, "more is packed than fits");
	/* a comparison that has nothing to compare with, the sum as a choice, a wide operand in a comparison or a product */
	in = whole;
	in.field[PVR_PRED] = 1;
	wrong_with(in, PVR_CMP, PVR_COMPARE_EQ, "a sum is compared with nothing");
	in = whole;
	in.field[PVR_CMP] = PVR_COMPARE_ZERO;
	in.field[PVR_IF_TRUE] = 2;
	wrong_with(in, PVR_CMP_ON, 1, "a choice of the sum");
	in = whole;
	in.field[PVR_CMP] = PVR_COMPARE_ZERO;
	in.field[PVR_CMP_ON] = 1;
	wrong_with(in, PVR_S0_TYPE, PVR_TYPE_U64, "no room for its upper word");
	wrong_with(in, PVR_S1_TYPE, PVR_TYPE_U64, "no room for its upper word");
	wrong_with(pvr_make_integer(PVR_INTEGER_MUL, PVR_TYPE_U32, temp(9), temp(0), PVR_ZERO, temp(1)), PVR_S0_TYPE, PVR_TYPE_U64, "no room for its upper word");
	in = whole;
	in.field[PVR_S0_TYPE] = PVR_TYPE_U16;
	wrong_with(in, PVR_S0_PART, 2, "a part of a word that it does not have");
	in = pvr_make_float(PVR_FLOAT_ADD, temp(9), temp(0), PVR_ZERO, temp(1));
	in.field[PVR_CHAIN_BANK] = PVR_BANK_CHAIN;
	wrong_with(in, PVR_CHAIN_OP, 3, "a chain that is not known");
	in = pvr_make_float_most(temp(9), temp(0), temp(1));
	wrong_with(in, PVR_CMP_TO, 3, "a float comparison that is not known");
	in.field[PVR_CMP] = 7;
	wrong_with(in, PVR_CMP_TO, 1, "a float comparison that is not known");
	in.field[PVR_CMP] = 6;
	wrong_with(in, PVR_CMP_TO, 3, "a float comparison that is not known");
}

/* the last register of each bank is there, the next one is not */
static void
test_banks(void)
{
	static const struct { enum pvr_bank bank; uint32_t registers; } banks[] = {
		{ PVR_BANK_TEMP, PVR_SIM_TEMPS }, { PVR_BANK_LOCAL, PVR_SIM_LOCALS }, { PVR_BANK_CHAIN, PVR_SIM_CHAINS },
		{ PVR_BANK_SHARED, PVR_SIM_SHAREDS }, { PVR_BANK_INPUT, PVR_SIM_INPUTS },
	};

	for EACH(i, banks) {
		struct pvr_instruction in = pvr_make_move(temp(9), PVR_ZERO);
		uint32_t words[8];

		pvr_sim_reset(&sim);
		CHECK(pvr_sim_put(&sim, banks[i].bank, banks[i].registers - 1, 5, PVR_SIM_ARITHMETIC));
		CHECK(!pvr_sim_put(&sim, banks[i].bank, banks[i].registers, 5, PVR_SIM_ARITHMETIC));
		CHECK(strstr(sim.wrong, "no such register") != NULL);
		/* the instruction cannot name one that is not there either */
		in.field[PVR_S2_BANK] = banks[i].bank;
		in.field[PVR_S2] = 1u << 11;
		CHECK(pvr_isa_encode(&in, words) == 0);
	}
	start(0, NULL);
	pvr_sim_give(&sim.input[3], 77);
	put_with(pvr_make_move(temp(9), pvr_register(PVR_BANK_INPUT, 3)), PVR_ISSUE_SYNC0, 0, 0);
	end(1);
	CHECK(run() && sim.temp[9].value == 77);
}

/* what the vendor's compiler makes and the makers do not */
static void
test_rare(void)
{
	struct pvr_instruction in;

	/* 1 or 0 out of a comparison */
	in = pvr_make_float_most(temp(9), temp(0), temp(1));
	in.field[PVR_CMP] = 7;
	in.field[PVR_CMP_TO] = 3;
	CHECK(one(in, bits(2.0f), bits(2.0f), 0, 0) == bits(1.0f) && one(in, bits(1.0f), bits(2.0f), 0, 0) == 0);
	/* a sum that also makes the condition: its own result against nothing */
	for (unsigned i = 0; i < 2; i++) {
		start(2, (const uint32_t[2]){ bits(3.0f), bits(i == 0 ? -3.0f : 1.0f) });
		in = pvr_make_float(PVR_FLOAT_ADD, temp(8), temp(0), PVR_ZERO, temp(1));
		in.field[PVR_CMP] = PVR_FLOAT_EQ;
		put_with(in, PVR_ISSUE_SYNC0, 0, 0);
		put_with(pvr_make_choice(temp(9), number(1), number(2)), PVR_ISSUE_SYNC0, 0, 0);
		end(1);
		CHECK(run() && sim.temp[9].value == (i == 0 ? 1u : 2u) && sim.temp[8].value == bits(i == 0 ? 0.0f : 4.0f));
	}
	/* a choice with one side turned round is a float again */
	for (unsigned i = 0; i < 2; i++) {
		start(2, (const uint32_t[2]){ bits(3.0f), i });
		put_with(pvr_make_integer_compare(PVR_COMPARE_ZERO, PVR_TYPE_U32, temp(1), PVR_ZERO), PVR_ISSUE_SYNC0, 0, 0);
		in = pvr_make_choice(temp(9), temp(0), temp(0));
		in.field[PVR_S2_NEG] = 1;
		put_with(in, PVR_ISSUE_SYNC0, 0, 1);
		end(1);
		CHECK(run() && sim.temp[9].value == bits(i == 0 ? -3.0f : 3.0f));
	}
	/* a condition of whole numbers has to be waited for by a float too, one of floats by a whole number */
	start(1, (const uint32_t[1]){ 1 });
	put_with(pvr_make_float_compare(PVR_FLOAT_EQ, temp(0), PVR_ZERO), PVR_ISSUE_SYNC0, 0, 0);
	in = pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, temp(1), temp(0), temp(0), PVR_ZERO);
	in.field[PVR_WHEN] = PVR_IF_SET;
	put(in);
	stops("before it was waited for");
	/* both operands wide, the upper word of the sum in the register behind the lower one */
	start(4, (const uint32_t[4]){ 0xffffffff, 0x10, 1, 0x20 });
	put(pvr_make_move(local(3), temp(3)));
	in = pvr_make_wide_sum(temp(8), PVR_NOWHERE, temp(0), temp(1), PVR_TYPE_U64, temp(2));
	in.field[PVR_CHAIN_BANK] = PVR_BANK_NEXT;
	in.field[PVR_S3_BANK] = PVR_BANK_LOCAL;
	in.field[PVR_S3] = 3;
	put_with(in, PVR_ISSUE_SYNC0, 0, 0);
	end(1);
	CHECK(run() && sim.temp[8].value == 0 && sim.temp[9].value == 0x31);
	/* a narrow result is compared as wide as it is: 200 + 100 in a byte is 44, 100 + 28 is negative */
	in = pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U8, temp(9), temp(0), temp(1), temp(2));
	in.field[PVR_S3_ON] = in.field[PVR_CMP_ON] = 1;
	in.field[PVR_CMP] = PVR_COMPARE_GT_ZERO;
	in.field[PVR_IF_TRUE] = 2;
	in.field[PVR_IF_FALSE] = 3;
	CHECK(one(in, 200, 56, 77, 0) == 0 && one(in, 200, 57, 77, 0) == 77);
	in.field[PVR_DST_TYPE] = in.field[PVR_S0_TYPE] = in.field[PVR_S1_TYPE] = PVR_TYPE_S16;
	CHECK(one(in, 0x7fff, 1, 77, 0) == 0 && one(in, 0x7ffe, 1, 77, 0) == 77);
	/* the bytes of a constant whose other bits nobody knows */
	in = pvr_make_mask(temp(9), pvr_register(PVR_BANK_CONSTANT, 2));
	in.field[PVR_MASK_WIDTH] = (in.field[PVR_MASK_WIDTH] & ~3u) | 1;
	CHECK(one(in, 0, 0, 0, 0) == (1u << 0x1c) - 1u);
	/* a field with its sign out of a mask that is not one: the width is the place of the top bit then */
	in = pvr_make_shift_right(PVR_SHIFT_RIGHT, temp(9), temp(0), temp(1));
	in.field[PVR_SHIFT] = 7;
	start(2, (const uint32_t[2]){ 1, 2 });
	put(in);
	stops("a shift that is not known");
	/* what is no number becomes nothing */
	CHECK(one(pvr_make_convert(PVR_FLOAT_TO_UNORM16, 2, temp(9), temp(0)), 0x7fc00000, bits(1.0f), 0, 0) == 0xffff0000);
	CHECK(one(pvr_make_convert(PVR_FLOAT_TO_SNORM16, 1, temp(9), temp(0)), 0x7fc00000, 0, 0, 0) == 0);
	/* one out of four bytes leaves the registers behind it alone */
	CHECK(one(pvr_make_convert(PVR_UNORM8_TO_FLOAT, 1, temp(9), temp(0)), 0xffffffff, 0, 0, 0) == bits(1.0f) && !sim.temp[10].there);
	in = pvr_make_move(temp(9), temp(0));
	in.field[PVR_S2_FMT] = PVR_FORMAT_HALF;
	CHECK((one(in, 0x7e00, 0, 0, 0) & 0x7fffffff) > 0x7f800000);
	/* one instruction is allowed as many times as was said, and no more */
	for (uint32_t most = 3; most > 1; most--) {
		start(0, NULL);
		put_with(pvr_make_move(temp(1), PVR_ZERO), 0, 0, 0);
		put_with(pvr_make_move(temp(1), PVR_ZERO), 0, 0, 0);
		end(0);
		sim.most = most;
		CHECK(run() == (most == 3));
		sim.most = 0;
	}
	/* a shader that is cut off in the middle of an instruction */
	start(0, NULL);
	put(pvr_make_move(temp(1), PVR_ZERO));
	program_words--;
	stops("");
}

static void
test_constants(void)
{
	uint32_t value = 42, index = 42;

	CHECK(pvr_constant(0, UINT32_MAX, &value) && value == 0);
	CHECK(pvr_constant_find(bits(1.0f), &index) && pvr_constant(index, UINT32_MAX, &value) && value == bits(1.0f));
	CHECK(pvr_constant_find(0xffffffff, &index) && pvr_constant(index, UINT32_MAX, &value) && value == 0xffffffff);
	value = 42;
	CHECK(!pvr_constant(PVR_CONSTANTS, 0, &value) && !pvr_constant(2, UINT32_MAX, &value) && value == 42);
	CHECK(pvr_constant(2, 0x1f00, &value) && (value & 0x1f00) == 0x1c00);
	CHECK(!pvr_constant_find(0x12345678, &index));
	for (uint32_t i = 0; i < PVR_CONSTANTS; i++) {
		/* no number twice */
		CHECK(!pvr_constant(i, UINT32_MAX, &value) || (pvr_constant_find(value, &index) && index == i));
	}
}

int
main(void)
{
	test_constants();
	test_floats();
	test_numbers();
	test_bits();
	test_slow();
	test_memory();
	test_narrow();
	test_group();
	test_loop();
	test_rare();
	test_banks();
	test_fields();
	test_stops();
	printf("pvr_sim_test: %u checks passed\n", checks);
	return 0;
}
