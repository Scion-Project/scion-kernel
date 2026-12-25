/* SPDX-License-Identifier: MIT-0 */
/* The instances of a task together (compiler/sim/pvr_sim_task.c): groups, branches, levels, what they share. */
#include "pvr_sim_test.h"

#define TASK    40u

static struct pvr_sim task[TASK];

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
	CHECK(pvr_sim_go_on(&sim, 1, program, program_words) && !sim.held && sim.temp[2].value == 33);
	start(1, (const uint32_t[1]){ 7 });
	put_with(pvr_make_store(1, temp(0), shared(0), PVR_NOWHERE), PVR_ISSUE_SYNC0, 0, 0);
	put(pvr_make_flow(PVR_FLOW_GROUP));
	end(0);
	stops("the group meets, with a store nobody waited for");
	/* a store that is through is not where the other tasks look before a fence */
	for (unsigned i = 0; i < 2; i++) {
		start(1, (const uint32_t[1]){ 7 });
		put_with(pvr_make_store(1, temp(0), shared(0), PVR_NOWHERE), PVR_ISSUE_FINE2, 4, 0);
		if (i == 1) {
			put_with(pvr_make_fence(), PVR_ISSUE_FINE0, 1, 0);
		}
		put(pvr_make_flow(PVR_FLOW_GROUP));
		end(0);
		if (i == 0) {
			stops("the group meets with a store that no fence was behind");
		} else {
			CHECK(run() && sim.held);
		}
	}
	/* what the others stored is there behind a fence */
	for (unsigned i = 0; i < 3; i++) {
		start(0, NULL);
		put(pvr_make_flow(PVR_FLOW_GROUP));
		if (i != 0) {
			put_with(pvr_make_fence(), PVR_ISSUE_FINE0, i == 2, 0);
		}
		put_with(pvr_make_load(1, temp(1), shared(0), PVR_NOWHERE), PVR_ISSUE_FINE0, 1, 0);
		end(0);
		CHECK(run() && sim.held);
		CHECK(pvr_sim_go_on(&sim, 1, program, program_words) == (i == 2));
	}
}

/* what is in a chain is still there behind a change of levels; the first of those says where all start */
static void
test_first(void)
{
	for (unsigned first = 0; first < 2; first++) {
		struct pvr_instruction in = pvr_make_levels(PVR_MASK_IN, 1);

		in.field[PVR_FIRST] = first;
		start(1, (const uint32_t[1]){ 7 });
		put_with(pvr_make_move(chain(0), temp(0)), PVR_ISSUE_SYNC0, 0, 0);
		put_with(in, PVR_ISSUE_SYNC1, 0, 1);
		put_with(pvr_make_flow(PVR_FLOW_WAIT), 0, 0, 2);
		put_with(pvr_make_move(temp(1), chain(0)), PVR_ISSUE_SYNC0, 0, 0);
		end(1);
		if (first != 0) {
			CHECK(run() && sim.temp[1].value == 7);
		} else {
			stops("does not set them");
		}
	}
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

/* one the core does not have ready: in shared register `value` */
static struct pvr_register
number_at(uint32_t value)
{
	pvr_sim_give(&sim.shared[value], value);
	return shared(value);
}

/* the program for all of `task`, temporary 0 of each being values[i] and the special register 14 its number */
static bool
run_task(const uint32_t values[TASK])
{
	for (unsigned i = 0; i < TASK; i++) {
		task[i] = sim;
		pvr_sim_give(&task[i].temp[0], values[i]);
		pvr_sim_give(&task[i].special[PVR_SPECIAL_INSTANCE], i);
	}
	return pvr_sim_run_task(task, TASK, program, program_words);
}

static void
stops_task(const uint32_t values[TASK], const char *why)
{
	bool good = run_task(values);

	if (good || strstr(task[0].wrong, why) == NULL) {
		fprintf(stderr, "pvr_sim_test: not stopped with \"%s\" but \"%s\"\n", why, good ? "nothing" : task[0].wrong);
		exit(1);
	}
	checks++;
}

/* levels change once everything before is through, and everything behind waits for that */
static void
put_levels(struct pvr_instruction in)
{
	struct pvr_instruction wait = pvr_make_flow(PVR_FLOW_WAIT);

	wait.field[PVR_WAIT_SYNC] = 1;
	put(wait);
	put_with(in, PVR_ISSUE_SYNC1, 0, 0);
	wait.field[PVR_WAIT_SYNC] = 2;
	put(wait);
}

static void
put_add(struct pvr_register to, struct pvr_register a, struct pvr_register b)
{
	put_with(pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, to, a, b, PVR_ZERO), PVR_ISSUE_SYNC0, 0, 0);
}

static void
put_compare(enum pvr_compare how, struct pvr_register a, struct pvr_register b)
{
	struct pvr_instruction wait = pvr_make_flow(PVR_FLOW_WAIT);

	wait.field[PVR_WAIT_SYNC] = 1;
	put(wait);
	put_with(pvr_make_integer_compare(how, PVR_TYPE_U32, a, b), PVR_ISSUE_SYNC0, 0, 0);
}

/* the same as test_levels() puts together */
static void
levels_in_c(uint32_t x, uint32_t out[2])
{
	uint32_t sum = 0, rounds = 0;

	if (x > 2) {
		for (;;) {
			sum += x;
			if (sum > 64) {
				break;
			}
			if (rounds == 3) {
				sum += 32;
				if (x == 7) {
					break;
				}
				sum += 2;
			} else {
				sum += 4;
			}
			rounds += 1;
		}
		sum += 8;
	} else {
		rounds = 16;
	}
	out[0] = sum;
	out[1] = rounds;
}

/* instances that go their own ways through ifs, a loop, and out of it from two depths */
static void
test_levels(void)
{
	const struct pvr_register x = temp(0), sum = temp(1), rounds = temp(2);
	struct pvr_instruction in;
	uint32_t values[TASK], want[2];
	unsigned back, none, behind;

	start(0, NULL);
	put(pvr_make_move(sum, PVR_ZERO));
	put_with(pvr_make_move(rounds, PVR_ZERO), PVR_ISSUE_SYNC0, 0, 0);
	put_compare(PVR_COMPARE_GT, x, number(2));
	in = pvr_make_levels_if(PVR_MASK_IN, 1, true);
	in.field[PVR_FIRST] = 1;
	put_levels(in);
	put_levels(pvr_make_levels(PVR_MASK_IN, 2));
	back = program_words;
	put_add(sum, sum, x);
	put_compare(PVR_COMPARE_GT, sum, number_at(64));
	in = pvr_make_leave(2);
	in.field[PVR_ASKS] = 1;
	put_levels(in);
	put_compare(PVR_COMPARE_EQ, rounds, number(3));
	put_levels(pvr_make_levels_if(PVR_MASK_IN, 1, true));
	none = program_words;
	put(pvr_make_branch(PVR_BRANCH_IF_NONE, 100));
	behind = program_words;
	put_add(sum, sum, number_at(32));
	put_compare(PVR_COMPARE_NE, x, number(7));
	put_levels(pvr_make_levels_if(PVR_MASK_IN, 1, false));
	put_levels(pvr_make_leave(4));
	put_levels(pvr_make_levels(PVR_MASK_OUT, 1));
	put_add(sum, sum, number(2));
	in = pvr_make_branch(PVR_BRANCH_IF_NONE, (int32_t)(program_words - none));
	CHECK(pvr_isa_encode(&in, program + none) == behind - none);
	put_levels(pvr_make_levels(PVR_MASK_ELSE, 1));
	put_add(sum, sum, number(4));
	put_levels(pvr_make_levels(PVR_MASK_OUT, 1));
	put_add(rounds, rounds, number(1));
	put_levels(pvr_make_levels(PVR_MASK_LOOP, 2));
	put(pvr_make_branch(PVR_BRANCH_IF_SET, (int32_t)back - (int32_t)program_words));
	put_add(sum, sum, number(8));
	put_levels(pvr_make_levels(PVR_MASK_ELSE, 1));
	put_with(pvr_make_move(rounds, number(16)), PVR_ISSUE_SYNC0, 0, 0);
	put_levels(pvr_make_levels(PVR_MASK_OUT, 1));
	end(0);
	for (unsigned k = 0; k < 4; k++) {
		for (unsigned i = 0; i < TASK; i++) {
			values[i] = k == 0 ? i : k == 1 ? 1 : k == 2 ? 7 : i % 3;
		}
		if (!run_task(values)) {
			fprintf(stderr, "pvr_sim_test: levels: %s, word %u\n", task[0].wrong, task[0].at);
			exit(1);
		}
		for (unsigned i = 0; i < TASK; i++) {
			levels_in_c(values[i], want);
			CHECK(task[i].temp[1].value == want[0] && task[i].temp[2].value == want[1]);
		}
	}
}

/* a local is one register for all: moved to by several it has what the first gave, and each can add to it in its turn */
static void
test_shared_by_all(void)
{
	uint32_t values[TASK], sum = 0;
	struct pvr_instruction in;
	unsigned back;

	for (unsigned i = 0; i < TASK; i++) {
		values[i] = 100 + 3 * i;
		sum += values[i];
	}
	start(0, NULL);
	put_with(pvr_make_integer_compare(PVR_COMPARE_GT, PVR_TYPE_U32, temp(0), number_at(128)), PVR_ISSUE_SYNC0, 0, 0);
	in = pvr_make_levels_if(PVR_MASK_IN, 1, true);
	in.field[PVR_FIRST] = 1;
	put_levels(in);
	put_with(pvr_make_move(local(0), temp(0)), PVR_ISSUE_SYNC1, 0, 0);
	put_with(pvr_make_move(temp(1), local(0)), PVR_ISSUE_SYNC0, 0, 2);
	put_levels(pvr_make_levels(PVR_MASK_OUT, 1));
	put(pvr_make_move(local(1), PVR_ZERO));
	put_with(pvr_make_move(local(2), PVR_ZERO), PVR_ISSUE_SYNC0, 0, 0);
	back = program_words;
	put_with(pvr_make_integer_compare(PVR_COMPARE_EQ, PVR_TYPE_U32, local(2), pvr_register(PVR_BANK_SPECIAL, PVR_SPECIAL_INSTANCE)),
	    PVR_ISSUE_SYNC1, 0, 1);
	in = pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, local(1), local(1), temp(0), PVR_ZERO);
	in.field[PVR_WHEN] = PVR_IF_SET;
	put_with(in, PVR_ISSUE_SYNC0, 0, 2);
	put(pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, local(2), local(2), number(1), PVR_ZERO));
	put_with(pvr_make_integer_compare(PVR_COMPARE_LT, PVR_TYPE_U32, local(2), number_at(64)), PVR_ISSUE_SYNC0, 0, 0);
	put_with(pvr_make_branch(PVR_BRANCH_IF_SET, (int32_t)back - (int32_t)program_words), 0, 0, 1);
	put_with(pvr_make_move(temp(2), local(1)), PVR_ISSUE_SYNC1, 0, 1);
	end(2);
	if (!run_task(values)) {
		fprintf(stderr, "pvr_sim_test: locals: %s, word %u\n", task[0].wrong, task[0].at);
		exit(1);
	}
	for (unsigned i = 0; i < TASK; i++) {
		CHECK(task[i].temp[1].there == (values[i] > 128) && (!task[i].temp[1].there || task[i].temp[1].value == 130));
		CHECK(task[i].temp[2].value == sum);
	}
}

/* what goes wrong only when there is more than one */
static void
test_task_stops(void)
{
	struct pvr_instruction in;
	uint32_t values[TASK];

	for (unsigned i = 0; i < TASK; i++) {
		values[i] = i;
	}
	start(0, NULL);
	put(pvr_make_integer(PVR_INTEGER_ADD, PVR_TYPE_U32, local(0), temp(0), number(1), PVR_ZERO));
	stops_task(values, "given more than one value");
	start(0, NULL);
	put(pvr_make_move(local(0), temp(0)));
	put(pvr_make_move(temp(1), local(0)));
	stops_task(values, "read before its result");
	start(0, NULL);
	put_compare(PVR_COMPARE_GT, temp(0), number(7));
	put_with(pvr_make_branch(PVR_BRANCH_IF_SET, 2), 0, 0, 1);
	stops_task(values, "some instances would take");
	start(0, NULL);
	put_levels(pvr_make_levels_none());
	put_compare(PVR_COMPARE_GT, temp(0), number(7));
	put_levels(pvr_make_levels_if(PVR_MASK_IN, 1, true));
	end(0);
	stops_task(values, "held up elsewhere");
	start(0, NULL);
	put_levels(pvr_make_levels_none());
	put_compare(PVR_COMPARE_GT, temp(0), number_at(64));
	put_levels(pvr_make_levels_if(PVR_MASK_IN, 1, true));
	put(pvr_make_branch(PVR_BRANCH_IF_SET, 2));
	stops_task(values, "when no instance goes on");
	start(0, NULL);
	put_levels(pvr_make_levels_none());
	put_with(pvr_make_levels(PVR_MASK_IN, 2), PVR_ISSUE_SYNC0, 0, 0);
	put(pvr_make_move(temp(1), PVR_ZERO));
	stops_task(values, "before the levels were waited for");
	start(0, NULL);
	put_levels(pvr_make_levels_none());
	put_with(pvr_make_move(temp(1), PVR_ZERO), PVR_ISSUE_SYNC0, 0, 0);
	put_with(pvr_make_levels(PVR_MASK_OUT, 1), PVR_ISSUE_SYNC1, 0, 0);
	stops_task(values, "come back before");
	start(0, NULL);
	put_with(pvr_make_move(temp(1), PVR_ZERO), PVR_ISSUE_SYNC0, 0, 1);
	stops_task(values, "tells the counter it waits for");
	start(0, NULL);
	put_levels(pvr_make_levels_none());
	put_levels(pvr_make_leave(1));
	put_levels(pvr_make_levels(PVR_MASK_LOOP, 2));
	stops_task(values, "a loop with levels that are not known");
	start(0, NULL);
	put_levels(pvr_make_levels_none());
	put_levels(pvr_make_leave(0));
	stops_task(values, "leaves and stays");
	start(0, NULL);
	put_levels(pvr_make_levels_none());
	put_levels(pvr_make_levels(PVR_MASK_IN, 0));
	stops_task(values, "do not change");
	start(0, NULL);
	put_levels(pvr_make_levels_none());
	put_levels(pvr_make_levels(PVR_MASK_OUT, 0));
	stops_task(values, "do not change");
	start(0, NULL);
	put_levels(pvr_make_levels_none());
	put_levels(pvr_make_levels(PVR_MASK_ELSE, 2));
	stops_task(values, "of more than one level");
	start(0, NULL);
	in = pvr_make_levels(PVR_MASK_ELSE, 1);
	in.field[PVR_FIRST] = 1;
	put_levels(in);
	stops_task(values, "a field that is not known");
	start(0, NULL);
	put_levels(pvr_make_levels_none());
	in = pvr_make_levels(PVR_MASK_IN, 1);
	in.field[PVR_ASKS_NOT] = 1;
	put_levels(in);
	stops_task(values, "a question to nobody");
	start(0, NULL);
	put(pvr_make_branch((enum pvr_when_branch)3, 2));
	stops_task(values, "a branch that is not known");
	CHECK(!pvr_sim_run_task(task, 0, program, program_words) && !pvr_sim_run_task(task, PVR_SIM_TASK + 1, program, program_words));
}

void
test_task(void)
{
	test_group();
	test_first();
	test_loop();
	test_levels();
	test_shared_by_all();
	test_task_stops();
}
