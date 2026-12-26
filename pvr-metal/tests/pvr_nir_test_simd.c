/* SPDX-License-Identifier: MIT-0 */
/* SIMD-group functions: every one in groups of several sizes, with some of the instances somewhere else meanwhile. */
#include "pvr_nir_test_draw.h"

#include "nir_constant_expressions.h"

#include <math.h>

#define WIDTH           32u
#define MARK            0xdeadbeefu     /* what those store that were somewhere else */
#define MOST            300u            /* instances in a group */

/* the picture that fragments are of */
#define PICTURE_WIDTH   24u
#define PICTURE_PIXELS  288u

struct simd_case {
	const char *name;
	nir_intrinsic_op op;
	nir_op with;                    /* reductions and scans */
	unsigned bits, cluster;
};

static const struct simd_case cases[] = {
	{ "sum", nir_intrinsic_reduce, nir_op_iadd, 32, 0 }, { "sum of 64 bits", nir_intrinsic_reduce, nir_op_iadd, 64, 0 },
	{ "sum of 16 bits", nir_intrinsic_reduce, nir_op_iadd, 16, 0 }, { "sum of 8 bits", nir_intrinsic_reduce, nir_op_iadd, 8, 0 },
	{ "sum of floats", nir_intrinsic_reduce, nir_op_fadd, 32, 0 }, { "product", nir_intrinsic_reduce, nir_op_imul, 32, 0 },
	{ "product of floats", nir_intrinsic_reduce, nir_op_fmul, 32, 0 }, { "least", nir_intrinsic_reduce, nir_op_imin, 32, 0 },
	{ "most", nir_intrinsic_reduce, nir_op_imax, 32, 0 }, { "least without a sign", nir_intrinsic_reduce, nir_op_umin, 32, 0 },
	{ "most without a sign", nir_intrinsic_reduce, nir_op_umax, 32, 0 }, { "least of 16 bits", nir_intrinsic_reduce, nir_op_imin, 16, 0 },
	{ "least float", nir_intrinsic_reduce, nir_op_fmin, 32, 0 }, { "most float", nir_intrinsic_reduce, nir_op_fmax, 32, 0 },
	{ "and", nir_intrinsic_reduce, nir_op_iand, 32, 0 }, { "or", nir_intrinsic_reduce, nir_op_ior, 32, 0 },
	{ "exclusive or", nir_intrinsic_reduce, nir_op_ixor, 32, 0 }, { "and of truths", nir_intrinsic_reduce, nir_op_iand, 1, 0 },
	{ "or of truths", nir_intrinsic_reduce, nir_op_ior, 1, 0 }, { "sum of a quad", nir_intrinsic_reduce, nir_op_iadd, 32, 4 },
	{ "sum up to here", nir_intrinsic_inclusive_scan, nir_op_iadd, 32, 0 }, { "sum before", nir_intrinsic_exclusive_scan, nir_op_iadd, 32, 0 },
	{ "float sum before", nir_intrinsic_exclusive_scan, nir_op_fadd, 32, 0 }, { "product before", nir_intrinsic_exclusive_scan, nir_op_imul, 64, 0 },
	{ "ballot", nir_intrinsic_ballot, 0, 64, 0 }, { "any", nir_intrinsic_vote_any, 0, 1, 0 }, { "all", nir_intrinsic_vote_all, 0, 1, 0 },
	{ "same", nir_intrinsic_vote_ieq, 0, 32, 0 }, { "same float", nir_intrinsic_vote_feq, 0, 32, 0 }, { "is first", nir_intrinsic_elect, 0, 1, 0 },
	{ "first", nir_intrinsic_read_first_invocation, 0, 32, 0 }, { "first of 64 bits", nir_intrinsic_read_first_invocation, 0, 64, 0 },
	{ "broadcast", nir_intrinsic_read_invocation, 0, 32, 0 }, { "broadcast of 16 bits", nir_intrinsic_read_invocation, 0, 16, 0 },
	{ "shuffle", nir_intrinsic_shuffle, 0, 32, 0 }, { "shuffle of 64 bits", nir_intrinsic_shuffle, 0, 64, 0 },
	{ "shuffle of 8 bits", nir_intrinsic_shuffle, 0, 8, 0 }, { "shuffle up", nir_intrinsic_shuffle_up, 0, 32, 0 },
	{ "shuffle down", nir_intrinsic_shuffle_down, 0, 32, 0 }, { "shuffle xor", nir_intrinsic_shuffle_xor, 0, 32, 0 },
	{ "quad broadcast", nir_intrinsic_quad_broadcast, 0, 32, 0 }, { "quad across", nir_intrinsic_quad_swap_horizontal, 0, 32, 0 },
	{ "quad down", nir_intrinsic_quad_swap_vertical, 0, 32, 0 }, { "quad diagonal", nir_intrinsic_quad_swap_diagonal, 0, 32, 0 },
};

struct simd_group {
	const struct simd_case *what;
	unsigned n;                     /* instances */
	uint64_t value[MOST];
	uint32_t with[MOST];            /* the second operand */
	bool on[MOST];
};

/* ---- what it should be ---- */

static uint64_t
simd_two(const struct simd_case *what, uint64_t a, uint64_t b)
{
	nir_const_value x = nir_const_value_for_raw_uint(a, what->bits), y = nir_const_value_for_raw_uint(b, what->bits), to;
	nir_const_value *from[] = { &x, &y };

	nir_eval_const_opcode(what->with, &to, NULL, 1, what->bits, from, nir_fp_no_fast_math);
	return nir_const_value_as_uint(to, what->bits);
}

static bool
simd_counts(const struct simd_case *what, unsigned i, unsigned lane)
{
	switch (what->op) {
	case nir_intrinsic_inclusive_scan: return i <= lane;
	case nir_intrinsic_exclusive_scan: return i < lane;
	default: return what->cluster == 0 || i / what->cluster == lane / what->cluster;
	}
}

static bool
simd_like(const struct simd_case *what, uint64_t a, uint64_t b)
{
	return what->op == nir_intrinsic_vote_feq ? uif((uint32_t)a) == uif((uint32_t)b) : a == b;
}

/* what is read from another one: which, or -1 where that is not one that takes part. The instance itself behind either end */
static int
simd_from(const struct simd_group *g, unsigned at)
{
	unsigned lane = at % WIDTH, with = g->with[at];

	switch (g->what->op) {
	case nir_intrinsic_shuffle_xor: lane ^= with; break;
	case nir_intrinsic_shuffle_up: lane -= with; break;
	case nir_intrinsic_shuffle_down: lane += with; break;
	case nir_intrinsic_quad_broadcast: lane = (lane & ~3u) + with; break;
	case nir_intrinsic_quad_swap_horizontal: lane ^= 1; break;
	case nir_intrinsic_quad_swap_vertical: lane ^= 2; break;
	case nir_intrinsic_quad_swap_diagonal: lane ^= 3; break;
	default: lane = with; break;
	}
	if (lane >= WIDTH && g->what->op != nir_intrinsic_read_invocation) {
		return (int)at;
	}
	at = at / WIDTH * WIDTH + lane;
	return lane < WIDTH && at < g->n && g->on[at] ? (int)at : -1;
}

/* false: Metal does not say */
static bool
simd_want(const struct simd_group *g, unsigned at, uint64_t *want)
{
	unsigned base = at / WIDTH * WIDTH, end = MIN2(base + WIDTH, g->n), first = base;
	bool any = false, all = true, same = true;
	uint64_t mask = 0, sum;
	int from;

	while (!g->on[first]) {
		first++;
	}
	sum = nir_const_value_as_uint(nir_alu_binop_identity(g->what->with != 0 ? g->what->with : nir_op_iadd, g->what->bits), g->what->bits);
	for (unsigned i = base; i < end; i++) {
		if (g->on[i]) {
			any |= (g->value[i] & 1) != 0;
			all &= (g->value[i] & 1) != 0;
			same &= simd_like(g->what, g->value[i], g->value[first]);
			mask |= (g->value[i] & 1) << (i - base);
			sum = g->what->with != 0 && simd_counts(g->what, i - base, at - base) ? simd_two(g->what, sum, g->value[i]) : sum;
		}
	}
	switch (g->what->op) {
	case nir_intrinsic_reduce:
	case nir_intrinsic_inclusive_scan:
	case nir_intrinsic_exclusive_scan: *want = sum; return true;
	case nir_intrinsic_ballot: *want = mask; return true;
	case nir_intrinsic_vote_any: *want = any; return true;
	case nir_intrinsic_vote_all: *want = all; return true;
	case nir_intrinsic_vote_ieq:
	case nir_intrinsic_vote_feq: *want = same; return true;
	case nir_intrinsic_elect: *want = at == first; return true;
	case nir_intrinsic_read_first_invocation: *want = g->value[first]; return true;
	default: break;
	}
	from = simd_from(g, at);
	*want = from >= 0 ? g->value[from] : 0;
	return from >= 0;
}

/* ---- the shader ---- */

static nir_def *
simd_make(nir_builder *b, const struct simd_case *what, nir_def *value, nir_def *with)
{
	switch (what->op) {
	case nir_intrinsic_reduce: return nir_reduce(b, value, .reduction_op = what->with, .cluster_size = what->cluster);
	case nir_intrinsic_inclusive_scan: return nir_inclusive_scan(b, value, .reduction_op = what->with);
	case nir_intrinsic_exclusive_scan: return nir_exclusive_scan(b, value, .reduction_op = what->with);
	case nir_intrinsic_ballot: return nir_ballot(b, 1, 64, nir_i2b(b, nir_iand_imm(b, value, 1)));
	case nir_intrinsic_vote_any: return nir_vote_any(b, 1, value);
	case nir_intrinsic_vote_all: return nir_vote_all(b, 1, value);
	case nir_intrinsic_vote_ieq: return nir_vote_ieq(b, 1, value);
	case nir_intrinsic_vote_feq: return nir_vote_feq(b, 1, value);
	case nir_intrinsic_elect: return nir_elect(b, 1);
	case nir_intrinsic_read_first_invocation: return nir_read_first_invocation(b, value);
	case nir_intrinsic_read_invocation: return nir_read_invocation(b, value, with);
	case nir_intrinsic_shuffle: return nir_shuffle(b, value, with);
	case nir_intrinsic_shuffle_up: return nir_shuffle_up(b, value, with);
	case nir_intrinsic_shuffle_down: return nir_shuffle_down(b, value, with);
	case nir_intrinsic_shuffle_xor: return nir_shuffle_xor(b, value, with);
	case nir_intrinsic_quad_broadcast: return nir_quad_broadcast(b, value, with);
	case nir_intrinsic_quad_swap_horizontal: return nir_quad_swap_horizontal(b, value);
	case nir_intrinsic_quad_swap_vertical: return nir_quad_swap_vertical(b, value);
	case nir_intrinsic_quad_swap_diagonal: return nir_quad_swap_diagonal(b, value);
	default: return NULL;
	}
}

/* 16 bytes an instance: buffer 1 has its value, the second operand and whether it takes part, buffer 0 gets the answer */
static nir_def *
simd_answer(nir_builder *b, const struct simd_case *what, nir_def *value, nir_def *with)
{
	nir_def *made;

	value = nir_pack_64_2x32(b, value);
	value = what->bits == 1 ? nir_i2b(b, nir_iand_imm(b, nir_u2u32(b, value), 1)) : nir_u2uN(b, value, what->bits);
	made = simd_make(b, what, value, with);
	return nir_unpack_64_2x32(b, made->bit_size == 1 ? nir_b2i64(b, made) : nir_u2u64(b, made));
}

static nir_builder
simd_shader(const struct simd_case *what, unsigned x, unsigned y)
{
	nir_builder b = test_shader(what->name, x, y, 1);
	nir_def *at = nir_ishl_imm(&b, nir_load_local_invocation_index(&b), 4), *value = test_load(&b, 2, 32, 1, at);
	nir_def *with = test_load(&b, 2, 32, 1, nir_iadd_imm(&b, at, 8));

	test_store(&b, nir_imm_ivec2(&b, (int)MARK, (int)MARK), 0, at);
	nir_push_if(&b, nir_ine_imm(&b, nir_channel(&b, with, 1), 0));
	test_store(&b, simd_answer(&b, what, value, nir_channel(&b, with, 0)), 0, at);
	nir_pop_if(&b, NULL);
	return b;
}

static uint64_t
simd_value(const struct simd_case *what, bool alike)
{
	bool floats = what->op == nir_intrinsic_vote_feq || what->with == nir_op_fadd || what->with == nir_op_fmul || what->with == nir_op_fmin ||
	    what->with == nir_op_fmax;

	if (floats) {
		/* small whole ones and their negatives, but no 0: which 0 is less is nobody's business */
		return fui(alike ? 3.0f : (test_random() & 1 ? 1.0f : -1.0f) * (1.0f + (float)(test_random() % 9) / 8.0f));
	}
	return alike ? 1 : test_number(what->bits);
}

static struct run run;

/* any values for `n` of them, one of `off` not taking part, and in the shader's buffer */
static struct simd_group
simd_group(const struct simd_case *what, unsigned n, unsigned off)
{
	uint32_t *in = (uint32_t *)run.buffer[1];
	struct simd_group g = { .what = what, .n = n };
	bool alike = test_random() % 3 == 0;
	unsigned one = 0;

	for (unsigned i = 0; i < g.n; i++) {
		one = i % WIDTH == 0 ? test_random() % WIDTH : one;
		g.on[i] = off == 0 || test_random() % off != 0;
		g.value[i] = simd_value(what, alike && test_random() % 40 != 0);
		g.with[i] = what->op == nir_intrinsic_read_invocation ? one : what->op == nir_intrinsic_quad_broadcast ? i % 32 / 4 % 4 : test_random() % WIDTH;
		in[4 * i] = (uint32_t)g.value[i];
		in[4 * i + 1] = (uint32_t)(g.value[i] >> 32);
		in[4 * i + 2] = g.with[i];
		in[4 * i + 3] = g.on[i];
	}
	return g;
}

static void
simd_one(const struct simd_case *what, unsigned x, unsigned y, unsigned off)
{
	const uint32_t *out = (const uint32_t *)run.buffer[0];
	nir_builder b = simd_shader(what, x, y);
	const struct simd_group g = simd_group(what, x * y, off);

	run.groups[0] = run.groups[1] = run.groups[2] = 1;
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0; i < g.n; i++) {
		uint64_t got = (uint64_t)out[4 * i + 1] << 32 | out[4 * i], want = (uint64_t)MARK << 32 | MARK;

		if (!g.on[i] || simd_want(&g, i, &want)) {
			test_check(got == want, what->name, got, want);
		}
	}
}

/* a loop its instances leave one after the other: how many are left each time, added up */
static void
simd_leaving(void)
{
	nir_builder b = test_shader("fewer each time", 100, 1, 1);
	nir_def *me = nir_load_local_invocation_index(&b);
	nir_variable *sum = nir_local_variable_create(b.impl, glsl_uint_type(), "sum"), *turn = nir_local_variable_create(b.impl, glsl_uint_type(), "turn");
	const uint32_t *out = (const uint32_t *)run.buffer[0];

	nir_store_var(&b, sum, nir_imm_int(&b, 0), 1);
	nir_store_var(&b, turn, nir_imm_int(&b, 0), 1);
	nir_push_loop(&b);
	nir_store_var(&b, sum, nir_iadd(&b, nir_load_var(&b, sum), nir_reduce(&b, nir_imm_int(&b, 1), .reduction_op = nir_op_iadd)), 1);
	nir_break_if(&b, nir_uge(&b, nir_load_var(&b, turn), nir_umod_imm(&b, me, 7)));
	nir_store_var(&b, turn, nir_iadd_imm(&b, nir_load_var(&b, turn), 1), 1);
	nir_pop_loop(&b, NULL);
	test_store(&b, nir_load_var(&b, sum), 0, nir_ishl_imm(&b, me, 2));
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0; i < 100; i++) {
		uint32_t want = 0;

		for (unsigned t = 0; t <= i % 7; t++) {
			for (unsigned k = i / WIDTH * WIDTH; k < MIN2(i / WIDTH * WIDTH + WIDTH, 100); k++) {
				want += k % 7 >= t;
			}
		}
		test_check(out[i] == want, "fewer each time", out[i], want);
	}
}

/* who an instance is */
static void
simd_numbers(unsigned x, unsigned y, bool later)
{
	nir_builder b = test_shader("simd numbers", x, y, 1);
	nir_def *at = nir_ishl_imm(&b, nir_load_local_invocation_index(&b), 4);
	nir_def *all[] = { nir_load_subgroup_invocation(&b), nir_load_subgroup_id(&b), nir_load_num_subgroups(&b), nir_load_subgroup_size(&b) };
	const uint32_t *out = (const uint32_t *)run.buffer[0];

	b.shader->info.workgroup_size_variable = later;
	run.local[0] = x;
	run.local[1] = y;
	run.local[2] = 1;
	test_store(&b, nir_vec(&b, all, 4), 0, at);
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0; i < x * y; i++) {
		test_check(out[4 * i] == i % WIDTH, "simd lane", out[4 * i], i % WIDTH);
		test_check(out[4 * i + 1] == i / WIDTH, "simd group", out[4 * i + 1], i / WIDTH);
		test_check(out[4 * i + 2] == DIV_ROUND_UP(x * y, WIDTH), "simd groups", out[4 * i + 2], DIV_ROUND_UP(x * y, WIDTH));
		test_check(out[4 * i + 3] == WIDTH, "simd width", out[4 * i + 3], WIDTH);
	}
}

/* ---- vertices and fragments ---- */

/* what one reads from another it reads from any; the rest is of those that are seen */
static bool
simd_of_all(const struct simd_case *what)
{
	switch (what->op) {
	case nir_intrinsic_shuffle:
	case nir_intrinsic_shuffle_xor:
	case nir_intrinsic_shuffle_up:
	case nir_intrinsic_shuffle_down:
	case nir_intrinsic_quad_broadcast:
	case nir_intrinsic_quad_swap_horizontal:
	case nir_intrinsic_quad_swap_vertical:
	case nir_intrinsic_quad_swap_diagonal: return true;
	default: return what->cluster == 4;
	}
}

/* pixels come a quad at a time, along a row of quads (run_fragments()) */
static unsigned
simd_pixel(unsigned i)
{
	unsigned quad = i / 4;

	return (quad / (PICTURE_WIDTH / 2) * 2 + (i >> 1 & 1)) * PICTURE_WIDTH + quad % (PICTURE_WIDTH / 2) * 2 + (i & 1);
}

/* the number of a fragment among them, by where it is */
static nir_def *
simd_number(nir_builder *b)
{
	nir_def *at = nir_f2u32(b, nir_load_frag_coord(b)), *x = nir_channel(b, at, 0), *y = nir_channel(b, at, 1);
	nir_def *quad = nir_iadd(b, nir_imul_imm(b, nir_ushr_imm(b, y, 1), PICTURE_WIDTH / 2), nir_ushr_imm(b, x, 1));

	return nir_ior(b, nir_ishl_imm(b, quad, 2), nir_ior(b, nir_iand_imm(b, x, 1), nir_ishl_imm(b, nir_iand_imm(b, y, 1), 1)));
}

/* some of them not covered, and some that are given up before: those are the ones with a `with` of 1 << 16 */
static void
simd_fragments(const struct simd_case *what)
{
	static uint32_t storage[PICTURE_PIXELS * 4];
	static bool covered[PICTURE_PIXELS];
	nir_builder b = test_stage(MESA_SHADER_FRAGMENT, what->name);
	struct pvr_fragment_state state = { 0 };
	struct run_area area = { .width = PICTURE_WIDTH, .height = PICTURE_PIXELS / PICTURE_WIDTH, .pixel = storage, .covered = covered };
	struct simd_group g = simd_group(what, PICTURE_PIXELS, 4);
	nir_def *at = nir_ishl_imm(&b, simd_number(&b), 4), *with = test_load(&b, 1, 32, 1, nir_iadd_imm(&b, at, 8));
	struct test_triangle triangle;
	bool seen[PICTURE_PIXELS];

	area.pixel_words = test_target(&state, 0, PIPE_FORMAT_R32G32B32A32_UINT);
	test_triangle(&triangle);
	memset(storage, 0x5a, sizeof(storage));
	for (unsigned i = 0; i < g.n; i++) {
		bool gone = !g.on[i] && test_random() % 2 != 0;

		covered[simd_pixel(i)] = g.on[i] || gone;
		((uint32_t *)run.buffer[1])[4 * i + 2] |= (uint32_t)gone << 16;
		seen[i] = g.on[i];
		g.on[i] |= simd_of_all(what);
	}
	nir_demote_if(&b, nir_uge_imm(&b, with, 1u << 16));
	test_give(&b, FRAG_RESULT_DATA0, nir_pad_vec4(&b, simd_answer(&b, what, test_load(&b, 2, 32, 1, at), nir_iand_imm(&b, with, 0xffff))), GLSL_TYPE_UINT);
	if (!test_fragments(&b, &state, &run, &triangle, &area)) {
		return;
	}
	for (unsigned i = 0; i < g.n; i++) {
		const uint32_t *word = &storage[4 * simd_pixel(i)];
		uint64_t got = (uint64_t)word[1] << 32 | word[0], want;

		if (seen[i] && simd_want(&g, i, &want)) {
			test_check(got == want, what->name, got, want);
		}
	}
}

static void
simd_vertices(const struct simd_case *what)
{
	static const uint32_t draw[4] = { 0, 100, 0, 3 };
	static uint32_t results[MOST * PVR_SIM_RESULTS];
	const struct pvr_vertex_state state = { 0 };
	nir_builder b = test_stage(MESA_SHADER_VERTEX, what->name);
	const struct simd_group g = simd_group(what, MOST, 0);
	nir_def *at = nir_ishl_imm(&b, nir_iadd(&b, nir_load_vertex_id(&b), nir_imul_imm(&b, nir_load_instance_id(&b), draw[1])), 4);
	nir_def *answer = simd_answer(&b, what, test_load(&b, 2, 32, 1, at), test_load(&b, 1, 32, 1, nir_iadd_imm(&b, at, 8)));

	test_give(&b, VARYING_SLOT_POS, nir_imm_vec4(&b, 0.0f, 0.0f, 0.0f, 1.0f), GLSL_TYPE_FLOAT);
	test_give(&b, VARYING_SLOT_VAR0, answer, GLSL_TYPE_UINT);
	if (!test_vertices(&b, &state, &run, draw, results)) {
		return;
	}
	for (unsigned i = 0; i < g.n; i++) {
		/* the tasks of a draw are 128, 128 and 44 long: as those of one group would be */
		const uint32_t *word = &results[i * run.program.vertex.words + PVR_POSITION_WORDS];
		uint64_t got = (uint64_t)word[1] << 32 | word[0], want;

		if (simd_want(&g, i, &want)) {
			test_check(got == want, what->name, got, want);
		}
	}
}

void
test_simd(void)
{
	static const unsigned sizes[][2] = { { 1, 1 }, { 7, 1 }, { 8, 4 }, { 10, 10 }, { 150, 2 } };

	memset(&run, 0, sizeof(run));
	for (unsigned i = 0; i < ARRAY_SIZE(cases); i++) {
		for (unsigned k = 0; k < ARRAY_SIZE(sizes); k++) {
			simd_one(&cases[i], sizes[k][0], sizes[k][1], 0);
			simd_one(&cases[i], sizes[k][0], sizes[k][1], 2 + test_random() % 6);
		}
		simd_fragments(&cases[i]);
		simd_fragments(&cases[i]);
		simd_vertices(&cases[i]);
	}
	simd_leaving();
	simd_numbers(9, 9, false);
	simd_numbers(150, 2, false);
	simd_numbers(20, 3, true);
}
