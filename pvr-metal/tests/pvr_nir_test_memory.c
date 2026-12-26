/* SPDX-License-Identifier: MIT-0 */
/* Loads and stores of every width, atomics, what a group shares and where its instances wait for each other. */
#include "pvr_nir_test.h"

static struct run run;

static void
memory_start(uint32_t x, uint32_t y, uint32_t z)
{
	memset(&run, 0, sizeof(run));
	run.groups[0] = x;
	run.groups[1] = y;
	run.groups[2] = z;
	for (unsigned i = 0; i < RUN_BYTES; i++) {
		run.buffer[0][i] = (uint8_t)test_random();
	}
}

/* a vector from one buffer to another, at addresses that are only as even as its elements are, or less */
static void
memory_copy(unsigned words, unsigned bits, unsigned align)
{
	nir_builder b = test_shader("copy", 16, 1, 1);
	nir_def *which, *offset, *value;
	unsigned stride = 128, shift = align, bytes = words * bits / 8;

	memory_start(1, 1, 1);
	which = nir_load_local_invocation_index(&b);
	offset = nir_iadd_imm(&b, nir_imul_imm(&b, which, stride), shift);
	value = nir_load_ssbo(&b, words, bits, nir_imm_int(&b, 0), offset, .align_mul = align);
	nir_store_ssbo(&b, value, nir_imm_int(&b, 1), offset, .align_mul = align);
	if (!test_run(&b, &run)) {
		fprintf(stderr, "  %u times %u bits, aligned to %u\n", words, bits, align);
		return;
	}
	for (unsigned i = 0; i < 16 * stride; i++) {
		bool there = i % stride >= shift && i % stride < shift + bytes;

		test_check(run.buffer[1][i] == (there ? run.buffer[0][i] : 0), "copy", run.buffer[1][i], there ? run.buffer[0][i] : 0);
	}
}

/* two words, and a word an address gives, that say they are at an even address and are not: they are halves[n], or
 * `more` bytes behind something */
static void
memory_promise(unsigned size, unsigned more)
{
	nir_builder b = test_shader("promise", 16, 1, 1);
	nir_def *which, *offset, *value, *address;

	memory_start(1, 1, 1);
	which = nir_load_local_invocation_index(&b);
	offset = nir_iadd_imm(&b, nir_ishl_imm(&b, nir_iadd_imm(&b, nir_imul_imm(&b, which, 9), 1), size), more);
	value = nir_load_ssbo(&b, 2, 32, nir_imm_int(&b, 0), offset, .align_mul = 8);
	nir_store_ssbo(&b, value, nir_imm_int(&b, 1), offset, .align_mul = 8);
	address = nir_iadd(&b, nir_imm_int64(&b, (int64_t)RUN_ADDRESS(0)), nir_u2u64(&b, nir_imul_imm(&b, which, 1u << size)));
	address = nir_iadd_imm(&b, address, 1u << size);
	test_store(&b, nir_load_global(&b, 1, 32, address, .align_mul = 4), 1, nir_iadd_imm(&b, nir_imul_imm(&b, which, 4), 12288));
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0; i < 16; i++) {
		const unsigned at = ((9 * i + 1) << size) + more;

		test_check(memcmp(run.buffer[1] + at, run.buffer[0] + at, 8) == 0, "promise", i, at);
		test_check(memcmp(run.buffer[1] + 12288 + 4 * i, run.buffer[0] + ((i + 1) << size), 4) == 0, "promise: an address", i, 0);
	}
}

/* constants, an address, a store with holes and the size of a buffer */
static void
memory_kinds(void)
{
	nir_builder b = test_shader("kinds", 4, 1, 1);
	nir_def *which, *at, *constant, *address, *four;
	uint32_t *out = (uint32_t *)run.buffer[1], *in = (uint32_t *)run.buffer[0];
	uint64_t place = RUN_ADDRESS(0) + 256;

	memory_start(1, 1, 1);
	memcpy(run.buffer[0] + 128, &place, 8);
	which = nir_load_local_invocation_index(&b);
	at = nir_imul_imm(&b, which, 32);
	constant = nir_load_ubo(&b, 2, 32, nir_imm_int(&b, 0), nir_imul_imm(&b, which, 8), .align_mul = 8, .range = ~0);
	address = nir_load_ssbo(&b, 1, 64, nir_imm_int(&b, 0), nir_imm_int(&b, 128), .align_mul = 8);
	address = nir_iadd(&b, address, nir_u2u64(&b, nir_imul_imm(&b, which, 4)));
	four = nir_vec4(&b, nir_channel(&b, constant, 1), which, nir_channel(&b, constant, 0), nir_load_global(&b, 1, 32, address, .align_mul = 4));
	nir_store_ssbo(&b, four, nir_imm_int(&b, 1), at, .align_mul = 32, .write_mask = 0xd);
	nir_store_ssbo(&b, nir_get_ssbo_size(&b, 32, nir_imm_int(&b, 1), .access = 0), nir_imm_int(&b, 1), nir_iadd_imm(&b, at, 16), .align_mul = 4);
	if (!test_run(&b, &run)) {
		return;
	}
	test_check(!run.program.atomics, "kinds: no atomics", 1, 0);
	for (unsigned i = 0; i < 4; i++) {
		test_check(out[8 * i] == in[2 * i + 1], "kinds: a constant", out[8 * i], in[2 * i + 1]);
		test_check(out[8 * i + 1] == 0, "kinds: the hole", out[8 * i + 1], 0);
		test_check(out[8 * i + 2] == in[2 * i], "kinds: a constant", out[8 * i + 2], in[2 * i]);
		test_check(out[8 * i + 3] == in[64 + i], "kinds: from an address", out[8 * i + 3], in[64 + i]);
		test_check(out[8 * i + 4] == RUN_BYTES, "kinds: the size", out[8 * i + 4], RUN_BYTES);
	}
}

/* 64 bits and vectors that come from different branches and go round a loop */
static void
memory_paths(void)
{
	nir_builder b = test_shader("paths", 8, 1, 1);
	nir_def *which, *first, *odd, *address, *here, *there, *four, *was, *part;
	nir_variable *at = nir_local_variable_create(b.impl, glsl_uint64_t_type(), "at");
	nir_variable *v = nir_local_variable_create(b.impl, glsl_vec4_type(), "v"), *turn = nir_local_variable_create(b.impl, glsl_uint_type(), "turn");
	uint32_t *in = (uint32_t *)run.buffer[0], *out = (uint32_t *)run.buffer[1], *sum = (uint32_t *)run.buffer[2];

	memory_start(1, 1, 1);
	which = nir_load_local_invocation_index(&b);
	odd = nir_ine_imm(&b, nir_iand_imm(&b, which, 1), 0);
	first = nir_imul_imm(&b, which, 16);
	nir_push_if(&b, odd);
	here = test_load(&b, 4, 32, 0, first);
	nir_push_else(&b, NULL);
	there = test_load(&b, 4, 32, 0, nir_iadd_imm(&b, first, 1024));
	nir_pop_if(&b, NULL);
	four = nir_if_phi(&b, here, there);
	nir_push_if(&b, odd);
	nir_store_var(&b, at, nir_imm_int64(&b, (int64_t)(RUN_ADDRESS(2) + 512)), 1);
	nir_push_else(&b, NULL);
	nir_store_var(&b, at, nir_iadd_imm(&b, nir_u2u64(&b, nir_imul_imm(&b, which, 4)), RUN_ADDRESS(2)), 1);
	nir_pop_if(&b, NULL);
	nir_store_var(&b, v, four, 15);
	nir_store_var(&b, turn, nir_imm_int(&b, 0), 1);
	nir_push_loop(&b);
	nir_break_if(&b, nir_uge(&b, nir_load_var(&b, turn), which));
	nir_store_var(&b, turn, nir_iadd_imm(&b, nir_load_var(&b, turn), 1), 1);
	part = nir_load_var(&b, v);
	nir_store_var(&b, v, nir_vec4(&b, nir_channel(&b, part, 1), nir_channel(&b, part, 2), nir_channel(&b, part, 3), nir_channel(&b, part, 0)), 15);
	nir_pop_loop(&b, NULL);
	address = nir_load_var(&b, at);
	was = nir_global_atomic(&b, 32, address, nir_iadd_imm(&b, which, 1), .atomic_op = nir_atomic_op_iadd);
	nir_global_atomic_swap(&b, 32, nir_iadd_imm(&b, address, 1024), nir_imm_int(&b, 0), nir_iadd_imm(&b, which, 7), .atomic_op = nir_atomic_op_cmpxchg);
	address = nir_iadd_imm(&b, nir_u2u64(&b, nir_imul_imm(&b, which, 32)), RUN_ADDRESS(1));
	nir_store_global(&b, nir_load_var(&b, v), address, .align_mul = 16);
	test_store(&b, was, 1, nir_iadd_imm(&b, nir_imul_imm(&b, which, 32), 16));
	nir_store_ssbo(&b, nir_imm_int64(&b, 0x123456789abcdefll), nir_imm_int(&b, 1), nir_iadd_imm(&b, nir_imul_imm(&b, which, 32), 24), .align_mul = 8);
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0, all = 0; i < 8; i++) {
		for (unsigned k = 0; k < 4; k++) {
			uint32_t want = in[4 * i + (k + i) % 4 + (i % 2 != 0 ? 0 : 256)];

			test_check(out[8 * i + k] == want, "paths: a vector", out[8 * i + k], want);
		}
		test_check(out[8 * i + 4] == (i % 2 != 0 ? all : 0), "paths: a sum", out[8 * i + 4], i % 2 != 0 ? all : 0);
		all += i % 2 != 0 ? i + 1 : 0;
		test_check(out[8 * i + 6] == 0x89abcdef && out[8 * i + 7] == 0x1234567, "paths: 64 bits", out[8 * i + 6], 0x89abcdef);
		test_check(i % 2 != 0 || sum[i] == i + 1, "paths: alone", sum[i], i + 1);
	}
	test_check(sum[128] == 20, "paths: together", sum[128], 20);
	test_check(sum[384] == 8, "paths: the first one", sum[384], 8);
}

/* a loop over a list: where it is and whether it is at the end are made before the counters go on, and looked at after */
static void
memory_walk(void)
{
	nir_builder b = test_shader("walk", 8, 1, 1);
	nir_def *which, *address, *more, *value;
	nir_variable *low = nir_local_variable_create(b.impl, glsl_uint_type(), "low"), *turn = nir_local_variable_create(b.impl, glsl_uint_type(), "turn");
	nir_variable *sum = nir_local_variable_create(b.impl, glsl_uint_type(), "sum");
	const uint32_t *in = (const uint32_t *)run.buffer[0], *out = (const uint32_t *)run.buffer[1];

	memory_start(1, 1, 1);
	which = nir_load_local_invocation_index(&b);
	nir_store_var(&b, low, nir_iadd_imm(&b, nir_imul_imm(&b, which, 4), (uint32_t)RUN_ADDRESS(0)), 1);
	nir_store_var(&b, turn, nir_imm_int(&b, 0), 1);
	nir_store_var(&b, sum, nir_imm_int(&b, 0), 1);
	nir_push_loop(&b);
	address = nir_pack_64_2x32_split(&b, nir_load_var(&b, low), nir_imm_int(&b, (int)(RUN_ADDRESS(0) >> 32)));
	more = nir_ult(&b, nir_load_var(&b, turn), which);
	nir_store_var(&b, low, nir_iadd_imm(&b, nir_load_var(&b, low), 32), 1);
	nir_store_var(&b, turn, nir_iadd_imm(&b, nir_load_var(&b, turn), 1), 1);
	value = nir_load_global(&b, 1, 32, address, .align_mul = 4);
	nir_store_var(&b, sum, nir_iadd(&b, nir_load_var(&b, sum), nir_bcsel(&b, more, value, nir_imm_int(&b, 1000))), 1);
	nir_break_if(&b, nir_inot(&b, more));
	nir_pop_loop(&b, NULL);
	test_store(&b, nir_load_var(&b, sum), 1, nir_imul_imm(&b, which, 4));
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0; i < 8; i++) {
		uint32_t want = 1000;

		for (unsigned k = 0; k < i; k++) {
			want += in[i + 8 * k];
		}
		test_check(out[i] == want, "walk", out[i], want);
	}
}

static uint32_t
memory_atom(nir_atomic_op op, uint32_t was, uint32_t with, uint32_t find)
{
	switch (op) {
	case nir_atomic_op_iadd: return was + with;
	case nir_atomic_op_umin: return MIN2(was, with);
	case nir_atomic_op_umax: return MAX2(was, with);
	case nir_atomic_op_imin: return (uint32_t)MIN2((int32_t)was, (int32_t)with);
	case nir_atomic_op_imax: return (uint32_t)MAX2((int32_t)was, (int32_t)with);
	case nir_atomic_op_iand: return was & with;
	case nir_atomic_op_ior: return was | with;
	case nir_atomic_op_ixor: return was ^ with;
	case nir_atomic_op_xchg: return with;
	default: return was == find ? with : was;
	}
}

/* 64 instances one after the other on 4 words, in a buffer or in what their group shares */
static void
memory_atomic(nir_atomic_op op, bool of_group)
{
	nir_builder b = test_shader("atomic", 64, 1, 1);
	nir_def *which, *at, *with, *find, *was;
	uint32_t now[4] = { 0, 0, 0, 0 }, *in = (uint32_t *)run.buffer[0], *out = (uint32_t *)run.buffer[1];
	bool swap = op == nir_atomic_op_cmpxchg;

	memory_start(1, 1, 1);
	for (unsigned i = 0; swap && i < 64; i++) {
		in[2 * i + 1] = i < 4 ? 0 : i % 5 == 0 ? in[2 * i + 1] : in[2 * (i - 4)];
	}
	b.shader->info.shared_size = 64;
	which = nir_load_local_invocation_index(&b);
	at = nir_imul_imm(&b, nir_iand_imm(&b, which, 3), 4);
	with = test_load(&b, 1, 32, 0, nir_imul_imm(&b, which, 8));
	find = test_load(&b, 1, 32, 0, nir_iadd_imm(&b, nir_imul_imm(&b, which, 8), 4));
	if (of_group) {
		was = swap ? nir_shared_atomic_swap(&b, 32, at, find, with, .atomic_op = op, .base = 16) :
		    nir_shared_atomic(&b, 32, at, with, .atomic_op = op, .base = 16);
	} else {
		was = swap ? nir_ssbo_atomic_swap(&b, 32, nir_imm_int(&b, 2), at, find, with, .atomic_op = op) :
		    nir_ssbo_atomic(&b, 32, nir_imm_int(&b, 2), at, with, .atomic_op = op);
	}
	test_store(&b, was, 1, nir_imul_imm(&b, which, 4));
	if (!test_run(&b, &run)) {
		return;
	}
	test_check(run.program.atomics, "atomic: the program says so", 0, 1);
	for (unsigned i = 0; i < 64; i++) {
		test_check(out[i] == now[i % 4], "atomic: what was there", out[i], now[i % 4]);
		now[i % 4] = memory_atom(op, now[i % 4], in[2 * i], in[2 * i + 1]);
	}
	for (unsigned i = 0; !of_group && i < 4; i++) {
		test_check(((uint32_t *)run.buffer[2])[i] == now[i], "atomic: the end", ((uint32_t *)run.buffer[2])[i], now[i]);
	}
}

/* every instance says who it is */
static void
memory_who(unsigned x, unsigned y, unsigned z)
{
	nir_builder b = test_shader("who", x, y, z);
	unsigned size = x * y * z;
	nir_def *group, *local, *groups, *index;
	const uint32_t *out = (const uint32_t *)run.buffer[1];

	memory_start(2, 3, 2);
	group = nir_load_workgroup_id(&b);
	local = nir_load_local_invocation_id(&b);
	groups = nir_load_num_workgroups(&b);
	index = nir_iadd(&b, nir_imul(&b, nir_iadd(&b, nir_imul(&b, nir_channel(&b, group, 2), nir_channel(&b, groups, 1)), nir_channel(&b, group, 1)),
	    nir_channel(&b, groups, 0)), nir_channel(&b, group, 0));
	index = nir_iadd(&b, nir_imul_imm(&b, index, size), nir_load_local_invocation_index(&b));
	test_store(&b, nir_iadd(&b, nir_imul_imm(&b, nir_channel(&b, local, 0), 10000),
	    nir_iadd(&b, nir_imul_imm(&b, nir_channel(&b, local, 1), 100), nir_channel(&b, local, 2))), 1, nir_imul_imm(&b, index, 4));
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0; i < 12 * size; i++) {
		unsigned at = i % size, want = at % x * 10000 + at / x % y * 100 + at / x / y;

		test_check(out[i] == want, "who", out[i], want);
	}
}

static void
memory_meet(nir_builder *b)
{
	nir_barrier(b, .execution_scope = SCOPE_WORKGROUP, .memory_scope = SCOPE_WORKGROUP, .memory_semantics = NIR_MEMORY_ACQ_REL,
	    .memory_modes = nir_var_mem_shared);
}

/* each instance leaves a number for its neighbour, everybody waits, and it takes the one left for it; three times. One
 * in three goes another way in between */
static void
memory_barrier(unsigned size)
{
	nir_builder b = test_shader("barrier", size, 1, 1);
	nir_def *which, *next, *value, *other;
	const uint32_t *out = (const uint32_t *)run.buffer[1];

	memory_start(1, 2, 1);
	b.shader->info.shared_size = 4 * size;
	which = nir_load_local_invocation_index(&b);
	next = nir_umod_imm(&b, nir_iadd_imm(&b, which, 1), size);
	value = nir_iadd(&b, nir_imul_imm(&b, nir_iadd_imm(&b, which, 1), 1000), nir_channel(&b, nir_load_workgroup_id(&b), 1));
	for (unsigned i = 0; i < 3; i++) {
		nir_store_shared(&b, value, nir_imul_imm(&b, next, 4), .align_mul = 4);
		memory_meet(&b);
		value = nir_iadd_imm(&b, nir_load_shared(&b, 1, 32, nir_imul_imm(&b, which, 4), .align_mul = 4), 1);
		memory_meet(&b);
		other = nir_iadd_imm(&b, value, 0);
		nir_push_if(&b, nir_ieq_imm(&b, nir_umod_imm(&b, which, 3), 0));
		value = nir_iadd_imm(&b, other, 1000000);
		nir_pop_if(&b, NULL);
		value = nir_if_phi(&b, value, other);
	}
	test_store(&b, value, 1, nir_imul_imm(&b, nir_iadd(&b, which, nir_imul_imm(&b, nir_channel(&b, nir_load_workgroup_id(&b), 1), size)), 4));
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0; i < 2 * size; i++) {
		unsigned want = (i % size + size - 3) % size * 1000 + 1000 + i / size + 3;

		for (unsigned k = 0; k < 3; k++) {
			want += (i % size + size - k) % size % 3 == 0 ? 1000000 : 0;
		}
		test_check(out[i] == want, "barrier", out[i], want);
	}
}

/* an array of the shader's own, filled and then read by an index only known at run time, by two tasks of a group */
static void
memory_array(unsigned elements, unsigned words, unsigned bits)
{
	const struct glsl_type *type = glsl_array_type(glsl_vector_type(bits == 8 ? GLSL_TYPE_UINT8 : bits == 16 ? GLSL_TYPE_UINT16 :
	    bits == 64 ? GLSL_TYPE_UINT64 : GLSL_TYPE_UINT, words), elements, 0);
	nir_builder b = test_shader("array", 200, 1, 1);
	nir_variable *array = nir_local_variable_create(b.impl, type, "array"), *turn = nir_local_variable_create(b.impl, glsl_uint_type(), "turn");
	const uint32_t *out = (const uint32_t *)run.buffer[1];
	nir_def *which, *k, *number, *sum;

	memory_start(1, 1, 1);
	which = nir_load_local_invocation_index(&b);
	nir_store_var(&b, turn, nir_imm_int(&b, 0), 1);
	nir_push_loop(&b);
	k = nir_load_var(&b, turn);
	nir_break_if(&b, nir_uge_imm(&b, k, elements));
	number = nir_iadd(&b, nir_imul_imm(&b, which, 7), nir_imul_imm(&b, k, 3));
	nir_store_deref(&b, nir_build_deref_array(&b, nir_build_deref_var(&b, array), k), nir_replicate(&b, nir_u2uN(&b, number, bits), words),
	    nir_component_mask(words));
	nir_store_var(&b, turn, nir_iadd_imm(&b, k, 1), 1);
	nir_pop_loop(&b, NULL);
	k = nir_umod_imm(&b, nir_imul_imm(&b, which, 13), elements);
	number = nir_load_deref(&b, nir_build_deref_array(&b, nir_build_deref_var(&b, array), k));
	sum = nir_u2u32(&b, nir_channel(&b, number, words - 1));
	test_store(&b, sum, 1, nir_imul_imm(&b, which, 4));
	if (!test_run(&b, &run)) {
		fprintf(stderr, "  %u times %u times %u bits\n", elements, words, bits);
		return;
	}
	for (unsigned i = 0; i < 200; i++) {
		uint32_t want = (i * 7 + i * 13 % elements * 3) & (bits == 8 ? 0xffu : bits == 16 ? 0xffffu : UINT32_MAX);

		test_check(out[i] == want, "array", out[i], want);
	}
}

/* an array of constants, by a number nobody knows before: words and bytes, with some in front of it */
static void
test_tables(void)
{
	static uint32_t tables[24];
	nir_builder b = test_shader("memory: a table", 32, 1, 1);
	nir_def *i = nir_load_local_invocation_index(&b), *word, *byte;

	for (unsigned k = 0; k < ARRAY_SIZE(tables); k++) {
		tables[k] = test_random();
	}
	b.shader->constant_data = rzalloc_size(b.shader, sizeof(tables));
	memcpy(b.shader->constant_data, tables, sizeof(tables));
	b.shader->constant_data_size = sizeof(tables);
	word = nir_load_constant(&b, 2, 32, nir_imul_imm(&b, nir_iand_imm(&b, i, 7), 8), .base = 32, .range = 64, .align_mul = 8);
	byte = nir_load_constant(&b, 1, 8, i, .base = 3, .range = 64, .align_mul = 1);
	test_store(&b, nir_vec3(&b, nir_channel(&b, word, 0), nir_channel(&b, word, 1), nir_u2u32(&b, byte)), 0, nir_imul_imm(&b, i, 12));
	run.groups[0] = run.groups[1] = run.groups[2] = 1;
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned k = 0; k < 32; k++) {
		const uint32_t *got = (const uint32_t *)run.buffer[0] + 3 * k, want[3] = { tables[8 + k % 8 * 2], tables[9 + k % 8 * 2], ((const uint8_t *)tables)[3 + k] };

		for (unsigned n = 0; n < 3; n++) {
			test_check(got[n] == want[n], "memory: out of a table", got[n], want[n]);
		}
	}
}

void
test_memory(void)
{
	test_tables();
	static const nir_atomic_op atoms[] = { nir_atomic_op_iadd, nir_atomic_op_umin, nir_atomic_op_umax, nir_atomic_op_imin, nir_atomic_op_imax,
	    nir_atomic_op_iand, nir_atomic_op_ior, nir_atomic_op_ixor, nir_atomic_op_xchg, nir_atomic_op_cmpxchg };

	for (unsigned bits = 8; bits <= 64; bits *= 2) {
		for (unsigned words = 1; words <= 4; words++) {
			for (unsigned align = 1; align <= 16; align *= 2) {
				memory_copy(words, bits, align);
			}
		}
	}
	memory_copy(16, 32, 4);
	memory_promise(1, 32);
	memory_promise(2, 32);
	memory_promise(6, 34);
	memory_kinds();
	memory_paths();
	memory_walk();
	for (unsigned i = 0; i < ARRAY_SIZE(atoms); i++) {
		memory_atomic(atoms[i], false);
		memory_atomic(atoms[i], true);
	}
	memory_who(4, 3, 2);
	memory_who(1, 1, 1);
	memory_who(8, 8, 1);
	for (unsigned bits = 8; bits <= 64; bits *= 2) {
		memory_array(5, 1, bits);
		memory_array(40, 1, bits);
		memory_array(11, 3, bits);
	}
	/* above 128 the core needs to be told to wait; up to that a group runs as one */
	memory_barrier(16);
	memory_barrier(128);
	memory_barrier(200);
	memory_barrier(256);
}
