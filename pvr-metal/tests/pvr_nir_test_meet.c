/* SPDX-License-Identifier: MIT-0 */
/* Groups that meet where not all of their instances are: everybody is taken there all the same, or it is refused. */
#include "pvr_nir_test.h"

static struct run run;

static void
meet_start(void)
{
	memset(&run, 0, sizeof(run));
	run.groups[0] = 1;
	run.groups[1] = 2;
	run.groups[2] = 1;
}

static void
meet_all(nir_builder *b)
{
	nir_barrier(b, .execution_scope = SCOPE_WORKGROUP, .memory_scope = SCOPE_WORKGROUP, .memory_semantics = NIR_MEMORY_ACQ_REL,
	    .memory_modes = nir_var_mem_shared);
}

static void
meet_leave(nir_builder *b, nir_def *value, nir_def *whose)
{
	nir_store_shared(b, value, nir_imul_imm(b, whose, 4), .align_mul = 4);
}

static nir_def *
meet_take(nir_builder *b, nir_def *whose)
{
	return nir_load_shared(b, 1, 32, nir_imul_imm(b, whose, 4), .align_mul = 4);
}

/* only instances below `inside` leave a number for the next one, meet and take theirs; then those of one side of them again,
 * each side at a meeting of its own. The others are through at once, in whole tasks of a group */
static void
meet_inside(unsigned size, unsigned inside)
{
	nir_builder b = test_shader("meet inside", size, 1, 1);
	nir_def *which, *place, *next, *value, *left, *odd, *even;
	const uint32_t *out = (const uint32_t *)run.buffer[1];

	meet_start();
	b.shader->info.shared_size = 4 * size;
	which = nir_load_local_invocation_index(&b);
	place = nir_imul_imm(&b, nir_iadd(&b, which, nir_imul_imm(&b, nir_channel(&b, nir_load_workgroup_id(&b), 1), size)), 4);
	next = nir_umod_imm(&b, nir_iadd_imm(&b, which, 1), inside);
	test_store(&b, nir_imm_int(&b, 7), 1, place);
	nir_push_if(&b, nir_ult_imm(&b, which, inside));
	value = nir_iadd_imm(&b, which, 1000);
	meet_leave(&b, value, next);
	meet_all(&b);
	left = nir_iadd(&b, meet_take(&b, which), value);
	meet_all(&b);
	nir_push_if(&b, nir_ieq_imm(&b, nir_iand_imm(&b, which, 1), 1));
	meet_leave(&b, nir_iadd_imm(&b, which, 5000), which);
	meet_all(&b);
	odd = meet_take(&b, which);
	nir_push_else(&b, NULL);
	meet_leave(&b, nir_iadd_imm(&b, which, 9000), which);
	meet_all(&b);
	even = meet_take(&b, which);
	nir_pop_if(&b, NULL);
	test_store(&b, nir_iadd(&b, left, nir_if_phi(&b, odd, even)), 1, place);
	nir_pop_if(&b, NULL);
	if (!test_run(&b, &run)) {
		return;
	}
	for (unsigned i = 0; i < 2 * size; i++) {
		const unsigned at = i % size, want = at >= inside ? 7 : (at + inside - 1) % inside + 2000 + 2 * at + (at % 2 != 0 ? 5000 : 9000);

		test_check(out[i] == want, "meet inside", out[i], want);
	}
}

/* a number goes round the group, as often as a buffer says or, `own`, as an instance's own number does; `apart`: the loop is
 * for some of them only */
static nir_builder
meet_round(unsigned size, bool own, bool apart)
{
	nir_builder b = test_shader("meet round", size, 1, 1);
	nir_def *which, *place, *often, *times;
	nir_variable *value, *i;

	meet_start();
	((uint32_t *)run.buffer[0])[0] = 5;
	b.shader->info.shared_size = 4 * size;
	value = nir_local_variable_create(b.impl, glsl_uint_type(), "value");
	i = nir_local_variable_create(b.impl, glsl_uint_type(), "i");
	which = nir_load_local_invocation_index(&b);
	place = nir_imul_imm(&b, nir_iadd(&b, which, nir_imul_imm(&b, nir_channel(&b, nir_load_workgroup_id(&b), 1), size)), 4);
	often = test_load(&b, 1, 32, 0, nir_imm_int(&b, 0));
	times = own ? which : often;
	nir_store_var(&b, value, which, 1);
	nir_store_var(&b, i, nir_imm_int(&b, 0), 1);
	nir_push_if(&b, apart ? nir_ult_imm(&b, which, 3) : nir_ult_imm(&b, often, 1000));
	nir_push_loop(&b);
	nir_break_if(&b, nir_uge(&b, nir_load_var(&b, i), times));
	meet_leave(&b, nir_load_var(&b, value), nir_umod_imm(&b, nir_iadd_imm(&b, which, 1), size));
	meet_all(&b);
	nir_store_var(&b, value, meet_take(&b, which), 1);
	meet_all(&b);
	nir_store_var(&b, i, nir_iadd_imm(&b, nir_load_var(&b, i), 1), 1);
	nir_pop_loop(&b, NULL);
	nir_pop_if(&b, NULL);
	test_store(&b, nir_load_var(&b, value), 1, place);
	return b;
}

static void
meet_in_loops(unsigned size)
{
	const uint32_t *out = (const uint32_t *)run.buffer[1];
	nir_builder b = meet_round(size, false, false);

	if (test_run(&b, &run)) {
		for (unsigned i = 0; i < 2 * size; i++) {
			test_check(out[i] == (i % size + size - 5) % size, "meet round", out[i], (i % size + size - 5) % size);
		}
	}
	for (unsigned what = 0; what < 2; what++) {
		b = meet_round(size, what == 0, what == 1);
		test_check(!pvr_nir_compile(b.shader, &run.program) && run.program.wrong != NULL &&
		    strcmp(run.program.wrong, "a group meets in a loop that not all of it go round as often") == 0, "meet round: refused", what, 0);
		pvr_program_end(&run.program);
		ralloc_free(b.shader);
	}
}

void
test_meetings(void)
{
	meet_inside(16, 5);
	meet_inside(200, 20);
	meet_inside(256, 256);
	meet_in_loops(16);
	meet_in_loops(100);
}
