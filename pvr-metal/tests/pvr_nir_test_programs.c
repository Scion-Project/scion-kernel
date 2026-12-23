/* SPDX-License-Identifier: MIT-0 */
/*
 * Random programs: variables, arithmetic, branches, loops that are left and cut short, early ends, loads and stores.
 * Each is made into NIR for the compiler and also run by a small interpreter, for several instances that go different ways.
 */
#include "pvr_nir_test.h"

#include "nir_constant_expressions.h"

#include <math.h>

#define VARIABLES_MOST  300u
#define STEPS_MOST      400u
#define INSTANCES       8u
#define EACH            (RUN_BYTES / INSTANCES)         /* bytes for an instance's variables */
#define SLOTS           16u             /* words of memory each instance has */
#define DEPTH_MOST      4u

enum step_kind { STEP_ALU, STEP_WIDE, STEP_FLOAT, STEP_MATH, STEP_VECTOR, STEP_LOAD, STEP_STORE, STEP_IF, STEP_ELSE, STEP_LOOP, STEP_END, STEP_BREAK, STEP_CONTINUE,
	STEP_RETURN, STEP_KINDS };

struct step {
	enum step_kind kind;
	nir_op op;
	unsigned to, a, b, c, other;    /* variables; for a block, `other` is where it ends or its other half starts */
	uint32_t number;
};

struct test_program {
	unsigned variables, count;
	struct step step[STEPS_MOST];
};

static const nir_op alu_ops[] = { nir_op_iadd, nir_op_isub, nir_op_imul, nir_op_iand, nir_op_ior, nir_op_ixor, nir_op_inot, nir_op_ineg,
	nir_op_ishl, nir_op_ushr, nir_op_ishr, nir_op_imin, nir_op_umax, nir_op_umul_high, nir_op_bit_count, nir_op_ufind_msb, nir_op_iabs,
	nir_op_udiv, nir_op_uadd_sat, nir_op_extract_u8, nir_op_urol };
static const nir_op wide_ops[] = { nir_op_iadd, nir_op_isub, nir_op_imul, nir_op_ixor, nir_op_umin, nir_op_ishl, nir_op_ushr };
static const nir_op float_ops[] = { nir_op_fadd, nir_op_fmul, nir_op_ffma, nir_op_fmin, nir_op_fmax };
static const nir_op math_ops[] = { nir_op_frcp, nir_op_frsq };
static const nir_op compare_ops[] = { nir_op_ilt, nir_op_uge, nir_op_ieq, nir_op_ine };

/* ---- making one ---- */

static struct step *
program_step(struct test_program *p, enum step_kind kind)
{
	struct step *s = &p->step[p->count++];

	*s = (struct step){ .kind = kind, .to = test_random() % p->variables, .a = test_random() % p->variables, .b = test_random() % p->variables,
		.c = test_random() % p->variables, .number = (uint32_t)test_number(32) };
	switch (kind) {
	case STEP_ALU: s->op = alu_ops[test_random() % ARRAY_SIZE(alu_ops)]; break;
	case STEP_WIDE: s->op = wide_ops[test_random() % ARRAY_SIZE(wide_ops)]; break;
	case STEP_FLOAT:
		s->op = float_ops[test_random() % ARRAY_SIZE(float_ops)];
		if (s->op == nir_op_fmin || s->op == nir_op_fmax) {
			s->number = 0;          /* which of 0 and -0 is less is nobody's business */
		}
		break;
	case STEP_MATH: s->op = math_ops[test_random() % ARRAY_SIZE(math_ops)]; break;
	default: s->op = compare_ops[test_random() % ARRAY_SIZE(compare_ops)]; break;
	}
	return s;
}

static void
program_list(struct test_program *p, unsigned depth, unsigned loops, unsigned length)
{
	unsigned start;

	for (unsigned i = 0; i < length && p->count < STEPS_MOST - 60; i++) {
		unsigned dice = test_random() % 24;

		if (dice < 2 && depth < DEPTH_MOST) {
			start = p->count;
			program_step(p, STEP_IF);
			program_list(p, depth + 1, loops, 1 + test_random() % 6);
			p->step[start].other = p->count;
			program_step(p, STEP_ELSE);
			program_list(p, depth + 1, loops, test_random() % 5);
			p->step[p->step[start].other].other = p->count;
			program_step(p, STEP_END)->other = p->count;
		} else if (dice == 2 && depth < DEPTH_MOST && loops < 2) {
			start = p->count;
			program_step(p, STEP_LOOP)->number = 1 + test_random() % 5;
			program_list(p, depth + 1, loops + 1, 2 + test_random() % 8);
			p->step[start].other = p->count;
			program_step(p, STEP_END)->other = start;
		} else if (dice == 3 && loops != 0) {
			program_step(p, test_random() % 2 != 0 ? STEP_BREAK : STEP_CONTINUE);
		} else if (dice == 4 && depth != 0 && test_random() % 4 == 0) {
			program_step(p, STEP_RETURN);
		} else {
			program_step(p, test_random() % (STEP_STORE + 1));
		}
	}
}

/* ---- running it ---- */

static uint64_t
program_op(nir_op op, unsigned bits, uint64_t a, uint64_t b)
{
	bool narrow = op == nir_op_ishl || op == nir_op_ushr || op == nir_op_ishr || op == nir_op_urol;
	nir_const_value x = nir_const_value_for_raw_uint(a, bits), y = nir_const_value_for_raw_uint(b, narrow ? 32 : bits), r;
	nir_const_value *from[2] = { &x, &y };
	uint16_t poison = 0;

	nir_eval_const_opcode(op, &r, &poison, 1, bits, from, 0);
	return nir_alu_type_get_type_size(nir_op_infos[op].output_type) == 1 ? r.b : nir_const_value_as_uint(r, bits);
}

static uint32_t
program_alu_b(const struct step *s, uint32_t b)
{
	return s->op == nir_op_udiv ? b | 1 : s->op == nir_op_extract_u8 ? s->number & 3 : (s->number & 0x100) != 0 ? s->number : b;
}

/* a number as a float, by two bits with its sign taken off and turned round */
static uint32_t
program_signed(uint32_t v, uint32_t how)
{
	return (fui((float)(int32_t)v) & ((how & 1) != 0 ? 0x7fffffffu : UINT32_MAX)) ^ ((how & 2) != 0 ? 0x80000000u : 0);
}

static void
program_simple(const struct step *s, uint32_t *v, uint32_t *memory)
{
	uint32_t a = v[s->a], b = v[s->b], c = v[s->c];
	uint64_t wide;

	switch (s->kind) {
	case STEP_ALU:
		v[s->to] = (uint32_t)program_op(s->op, 32, a, program_alu_b(s, b));
		break;
	case STEP_WIDE:
		wide = program_op(s->op, 64, a | (uint64_t)b << 32, s->op == nir_op_ishl || s->op == nir_op_ushr ? c : c | (uint64_t)a << 32);
		v[s->to] = (uint32_t)(wide >> 32);
		v[s->c] = (uint32_t)wide;
		break;
	case STEP_FLOAT:
		v[s->to] = s->op == nir_op_ffma ? fui(fmaf(uif(program_signed(a, s->number)), uif(program_signed(b, s->number >> 2)), uif(program_signed(c, s->number >> 4)))) :
		    (uint32_t)program_op(s->op, 32, program_signed(a, s->number), program_signed(b, s->number >> 2));
		break;
	case STEP_MATH:
		v[s->to] = (uint32_t)program_op(s->op, 32, fui((float)(a | 1)), 0);
		break;
	case STEP_VECTOR:
		a = a % (SLOTS / 4) * 4;
		wide = memory[a] ^ memory[a + 3];
		v[s->to] = memory[a + 1] + memory[a + 2];
		v[s->b] = (uint32_t)wide;
		memory[a] = b;
		memory[a + 1] = c;
		memory[a + 2] = s->number;
		memory[a + 3] = b;
		break;
	case STEP_LOAD:
		v[s->to] = memory[a % SLOTS];
		break;
	default:
		memory[a % SLOTS] = b;
		break;
	}
}

/* from step `at` on until `end`; what it stopped for */
static enum step_kind
program_go(const struct test_program *p, unsigned at, unsigned end, uint32_t *v, uint32_t *memory)
{
	while (at < end) {
		const struct step *s = &p->step[at];
		bool yes = s->kind >= STEP_IF && program_op(s->op, 32, v[s->a], v[s->b]) != 0;
		enum step_kind how = STEP_END;

		switch (s->kind) {
		case STEP_IF:
			how = yes ? program_go(p, at + 1, s->other, v, memory) : program_go(p, s->other + 1, p->step[s->other].other, v, memory);
			if (how != STEP_END) {
				return how;
			}
			at = p->step[s->other].other + 1;
			break;
		case STEP_LOOP:
			for (unsigned i = 0; i < s->number && how != STEP_BREAK && how != STEP_RETURN; i++) {
				how = program_go(p, at + 1, s->other, v, memory);
			}
			if (how == STEP_RETURN) {
				return how;
			}
			at = s->other + 1;
			break;
		case STEP_BREAK:
		case STEP_CONTINUE:
		case STEP_RETURN:
			if (yes) {
				return s->kind;
			}
			at++;
			break;
		default:
			program_simple(s, v, memory);
			at++;
			break;
		}
	}
	return STEP_END;
}

/* ---- the same in NIR ---- */

struct program_nir {
	nir_builder b;
	nir_variable *v[VARIABLES_MOST];
	nir_def *memory;                /* where an instance's words start */
};

static nir_def *
nir_slot(struct program_nir *n, nir_def *which, unsigned each)
{
	return nir_iadd(&n->b, n->memory, nir_imul_imm(&n->b, nir_umod_imm(&n->b, which, SLOTS / each), 4 * each));
}

static nir_def *
nir_program_signed(nir_builder *b, nir_def *v, uint32_t how)
{
	v = nir_i2f32(b, v);
	v = (how & 1) != 0 ? nir_fabs(b, v) : v;
	return (how & 2) != 0 ? nir_fneg(b, v) : v;
}

static nir_def *
nir_program_wide(struct program_nir *n, const struct step *s, nir_def *a, nir_def *b, nir_def *c)
{
	bool by_word = s->op == nir_op_ishl || s->op == nir_op_ushr;

	return nir_build_alu2(&n->b, s->op, nir_pack_64_2x32_split(&n->b, a, b), by_word ? c : nir_pack_64_2x32_split(&n->b, c, a));
}

static void
nir_program_simple(struct program_nir *n, const struct step *s)
{
	nir_builder *b = &n->b;
	nir_def *x = nir_load_var(b, n->v[s->a]), *y = nir_load_var(b, n->v[s->b]), *z = nir_load_var(b, n->v[s->c]), *r;

	switch (s->kind) {
	case STEP_ALU:
		if (s->op == nir_op_udiv) {
			y = nir_ior_imm(b, y, 1);
		} else if (s->op == nir_op_extract_u8) {
			y = nir_imm_int(b, (int)(s->number & 3));
		} else if ((s->number & 0x100) != 0) {
			y = nir_imm_int(b, (int)s->number);
		}
		r = nir_op_infos[s->op].num_inputs == 1 ? nir_build_alu1(b, s->op, x) : nir_build_alu2(b, s->op, x, y);
		nir_store_var(b, n->v[s->to], r, 1);
		break;
	case STEP_WIDE:
		r = nir_program_wide(n, s, x, y, z);
		nir_store_var(b, n->v[s->to], nir_unpack_64_2x32_split_y(b, r), 1);
		nir_store_var(b, n->v[s->c], nir_unpack_64_2x32_split_x(b, r), 1);
		break;
	case STEP_FLOAT:
		x = nir_program_signed(b, x, s->number);
		y = nir_program_signed(b, y, s->number >> 2);
		z = nir_program_signed(b, z, s->number >> 4);
		nir_store_var(b, n->v[s->to], s->op == nir_op_ffma ? nir_ffma(b, x, y, z) : nir_build_alu2(b, s->op, x, y), 1);
		break;
	case STEP_MATH:
		nir_store_var(b, n->v[s->to], nir_build_alu1(b, s->op, nir_u2f32(b, nir_ior_imm(b, x, 1))), 1);
		break;
	case STEP_VECTOR:
		x = nir_slot(n, x, 4);
		r = test_load(b, 4, 32, 2, x);
		nir_store_var(b, n->v[s->to], nir_iadd(b, nir_channel(b, r, 1), nir_channel(b, r, 2)), 1);
		nir_store_var(b, n->v[s->b], nir_ixor(b, nir_channel(b, r, 0), nir_channel(b, r, 3)), 1);
		test_store(b, nir_vec4(b, y, z, nir_imm_int(b, (int)s->number), y), 2, x);
		break;
	case STEP_LOAD:
		nir_store_var(b, n->v[s->to], test_load(b, 1, 32, 2, nir_slot(n, x, 1)), 1);
		break;
	default:
		test_store(b, y, 2, nir_slot(n, x, 1));
		break;
	}
}

static void
nir_program_list(struct program_nir *n, const struct test_program *p, unsigned at, unsigned end)
{
	nir_builder *b = &n->b;

	while (at < end) {
		const struct step *s = &p->step[at];
		nir_def *yes = s->kind >= STEP_IF ? nir_build_alu2(b, s->op, nir_load_var(b, n->v[s->a]), nir_load_var(b, n->v[s->b])) : NULL;
		nir_variable *turn;

		switch (s->kind) {
		case STEP_IF:
			nir_push_if(b, yes);
			nir_program_list(n, p, at + 1, s->other);
			nir_push_else(b, NULL);
			nir_program_list(n, p, s->other + 1, p->step[s->other].other);
			nir_pop_if(b, NULL);
			at = p->step[s->other].other + 1;
			break;
		case STEP_LOOP:
			turn = nir_local_variable_create(b->impl, glsl_uint_type(), "turn");
			nir_store_var(b, turn, nir_imm_int(b, 0), 1);
			nir_loop_add_continue_construct(nir_push_loop(b));
			nir_break_if(b, nir_uge_imm(b, nir_load_var(b, turn), s->number));
			nir_program_list(n, p, at + 1, s->other);
			nir_push_continue(b, NULL);
			nir_store_var(b, turn, nir_iadd_imm(b, nir_load_var(b, turn), 1), 1);
			nir_pop_loop(b, NULL);
			at = s->other + 1;
			break;
		case STEP_BREAK:
		case STEP_CONTINUE:
		case STEP_RETURN:
			nir_push_if(b, yes);
			nir_jump(b, s->kind == STEP_BREAK ? nir_jump_break : s->kind == STEP_CONTINUE ? nir_jump_continue :
			    s->number % 2 != 0 ? nir_jump_return : nir_jump_halt);
			nir_pop_if(b, NULL);
			at++;
			break;
		default:
			nir_program_simple(n, s);
			at++;
			break;
		}
	}
}

static void
program_test(unsigned number, struct run *run)
{
	static struct test_program p;
	struct program_nir n;
	uint32_t v[INSTANCES][VARIABLES_MOST], memory[INSTANCES][SLOTS];
	bool ended[INSTANCES];          /* early, before its variables are stored */
	nir_def *which;
	char name[32];

	/* now and then more than fit into the registers every operand can name, or into all of them */
	p.variables = number % 32 == 8 ? VARIABLES_MOST : number % 32 == 24 ? 110 : number % 8 == 0 ? 60 : 3 + test_random() % 14;
	p.count = 0;
	program_list(&p, 0, 0, 4 + test_random() % (number % 8 == 0 ? 120 : 40));
	snprintf(name, sizeof(name), "program %u", number);
	n.b = test_shader(name, INSTANCES, 1, 1);
	memset(run, 0, sizeof(*run));
	run->groups[0] = run->groups[1] = run->groups[2] = 1;
	which = nir_load_local_invocation_index(&n.b);
	n.memory = nir_imul_imm(&n.b, which, 4 * SLOTS);
	for (unsigned i = 0; i < INSTANCES; i++) {
		for (unsigned k = 0; k < SLOTS; k++) {
			memory[i][k] = (uint32_t)test_number(32);
		}
		for (unsigned k = 0; k < p.variables; k++) {
			v[i][k] = (uint32_t)test_number(32);
		}
		memcpy(run->buffer[2] + sizeof(memory[0]) * i, memory[i], sizeof(memory[0]));
		memcpy(run->buffer[0] + EACH * i, v[i], sizeof(v[0]));
		ended[i] = program_go(&p, 0, p.count, v[i], memory[i]) == STEP_RETURN;
	}
	for (unsigned k = 0; k < p.variables; k++) {
		n.v[k] = nir_local_variable_create(n.b.impl, glsl_uint_type(), "v");
		nir_store_var(&n.b, n.v[k], test_load(&n.b, 1, 32, 0, nir_iadd_imm(&n.b, nir_imul_imm(&n.b, which, EACH), 4 * k)), 1);
	}
	nir_program_list(&n, &p, 0, p.count);
	for (unsigned k = 0; k < p.variables; k++) {
		test_store(&n.b, nir_load_var(&n.b, n.v[k]), 1, nir_iadd_imm(&n.b, nir_imul_imm(&n.b, which, EACH), 4 * k));
	}
	if (!test_run(&n.b, run)) {
		return;
	}
	for (unsigned i = 0; i < INSTANCES; i++) {
		for (unsigned k = 0; k < p.variables; k++) {
			uint32_t got = ((uint32_t *)(run->buffer[1] + EACH * i))[k], want = ended[i] ? 0 : v[i][k];

			test_check(got == want, name, got, want);
		}
		for (unsigned k = 0; k < SLOTS; k++) {
			test_check(((uint32_t *)run->buffer[2])[SLOTS * i + k] == memory[i][k], name, ((uint32_t *)run->buffer[2])[SLOTS * i + k], memory[i][k]);
		}
	}
}

void
test_programs(unsigned n)
{
	static struct run run;

	for (unsigned i = 0; i < n; i++) {
		program_test(i, &run);
	}
}
