/* SPDX-License-Identifier: MIT-0 */
/*
 * SIMD-groups. The core has none: what it has is a task, up to 128 instances that run together, and registers all of
 * them share. A SIMD-group is PVR_SIMD_WIDTH of a task's instances, one after the other, as wide as on Apple's GPUs.
 *
 * Everything is made of one operation, for which NIR's read_invocation_cond_ir3 stands here: the 32-bit word of the
 * first instance of the task that goes on here and has the condition set, given to all; 0 when there is none.
 * pvr_nir_intrinsic.c knows it. What goes over all of a group goes through its instances one at a time.
 *
 * Vertices and fragments come 128 to a task as well. A quad of fragments is four instances one after the other, x in bit 0
 * of their number and y in bit 1 (freepvr's instruction notes say so of this very register). A fragment that is only there
 * for its neighbours' slopes, or that is gone, takes part in what a quad does and in nothing else: what a SIMD-group adds
 * up, counts or takes from its first one is of fragments that are seen.
 */
#include "pvr_nir_lower.h"
#include "pvr_nir.h"

#include "nir_builder.h"

#define PVR_SIMD_WIDTH          32u
#define PVR_TASK                128u
#define PVR_QUAD                4u

struct pvr_simd {
	nir_builder b;
	unsigned width;                 /* the most instances one can have, by the size of the shader's groups */
	unsigned groups;                /* ... and a task of them */
	nir_def *instance, *lane, *group;       /* in the task; in its SIMD-group; which of the task's that is */
	nir_def *seen;                  /* NULL: all are */
};

/* `is`, and of an instance that takes part */
static nir_def *
pvr_simd_seen(struct pvr_simd *s, nir_def *is)
{
	return s->seen != NULL ? nir_iand(&s->b, s->seen, is) : is;
}

/* the word of the first of its own SIMD-group with `is` set: each of the task's groups gets a turn */
static nir_def *
pvr_simd_first(struct pvr_simd *s, nir_def *word, nir_def *is)
{
	nir_builder *b = &s->b;
	nir_def *mine = NULL;

	is = pvr_simd_seen(s, is);
	for (unsigned g = 0; g < s->groups; g++) {
		nir_def *here = s->groups == 1 ? nir_imm_true(b) : nir_ieq_imm(b, s->group, g);
		nir_def *one = nir_read_invocation_cond_ir3(b, 32, word, nir_iand(b, here, is));

		mine = g == 0 ? one : nir_bcsel(b, here, one, mine);
	}
	return mine;
}

/* the word of the one with this number, the same number in the whole task */
static nir_def *
pvr_simd_numbered(struct pvr_simd *s, nir_def *word, nir_def *number)
{
	nir_builder *b = &s->b;
	nir_def *mine = NULL;

	for (unsigned g = 0; g < s->groups; g++) {
		nir_def *is = nir_ieq(b, s->instance, nir_iadd_imm(b, number, g * PVR_SIMD_WIDTH));
		nir_def *one = nir_read_invocation_cond_ir3(b, 32, word, is);

		mine = g == 0 ? one : nir_bcsel(b, nir_ieq_imm(b, s->group, g), one, mine);
	}
	return mine;
}

/* a value of any size as words, and back */
static unsigned
pvr_simd_apart(nir_builder *b, nir_def *value, nir_def *words[NIR_MAX_VEC_COMPONENTS * 2])
{
	unsigned n = 0;

	for (unsigned i = 0; i < value->num_components; i++) {
		nir_def *one = nir_channel(b, value, i);

		switch (one->bit_size) {
		case 1:
			words[n++] = nir_b2i32(b, one);
			break;
		case 64:
			words[n++] = nir_unpack_64_2x32_split_x(b, one);
			words[n++] = nir_unpack_64_2x32_split_y(b, one);
			break;
		default:
			words[n++] = nir_u2u32(b, one);
			break;
		}
	}
	return n;
}

static nir_def *
pvr_simd_whole(nir_builder *b, const nir_def *like, nir_def *const *words)
{
	nir_def *all[NIR_MAX_VEC_COMPONENTS];

	for (unsigned i = 0; i < like->num_components; i++) {
		switch (like->bit_size) {
		case 1: all[i] = nir_ine_imm(b, words[i], 0); break;
		case 64: all[i] = nir_pack_64_2x32_split(b, words[2 * i], words[2 * i + 1]); break;
		default: all[i] = nir_u2uN(b, words[i], like->bit_size); break;
		}
	}
	return nir_vec(b, all, like->num_components);
}

/* `value` as pvr_simd_first has it, or by a number that is there */
static nir_def *
pvr_simd_read(struct pvr_simd *s, nir_def *value, nir_def *is, nir_def *number)
{
	nir_def *words[NIR_MAX_VEC_COMPONENTS * 2];
	unsigned n = pvr_simd_apart(&s->b, value, words);

	for (unsigned i = 0; i < n; i++) {
		words[i] = number != NULL ? pvr_simd_numbered(s, words[i], number) : pvr_simd_first(s, words[i], is);
	}
	return pvr_simd_whole(&s->b, value, words);
}

static nir_def *
pvr_simd_any(struct pvr_simd *s, nir_def *is)
{
	return nir_ine_imm(&s->b, pvr_simd_first(s, nir_imm_int(&s->b, 1), is), 0);
}

static nir_def *
pvr_simd_all(struct pvr_simd *s, nir_def *is)
{
	return nir_inot(&s->b, pvr_simd_any(s, nir_inot(&s->b, is)));
}

/* each of the group's numbers in turn; what is between the two is done with it */
struct pvr_simd_turns {
	nir_loop *loop;
	nir_variable *at;
	nir_def *number;
};

static struct pvr_simd_turns
pvr_simd_turns(struct pvr_simd *s)
{
	struct pvr_simd_turns t = { .at = nir_local_variable_create(s->b.impl, glsl_uint_type(), "turn") };

	nir_store_var(&s->b, t.at, nir_imm_int(&s->b, 0), 1);
	t.loop = nir_push_loop(&s->b);
	t.number = nir_load_var(&s->b, t.at);
	return t;
}

static void
pvr_simd_turns_end(struct pvr_simd *s, struct pvr_simd_turns *t)
{
	nir_def *next = nir_iadd_imm(&s->b, t->number, 1);

	nir_store_var(&s->b, t->at, next, 1);
	nir_break_if(&s->b, nir_uge_imm(&s->b, next, s->width));
	nir_pop_loop(&s->b, t->loop);
}

/*
 * Every one asks for a number of its own. Who asks for one that is not there keeps what it has: Metal promises nothing, but
 * Apple's GPU leaves the register as it was, and the group blur of the camera's text styles divides by that.
 */
static nir_def *
pvr_simd_shuffle(struct pvr_simd *s, nir_def *value, nir_def *number)
{
	nir_builder *b = &s->b;
	nir_variable *mine = nir_local_variable_create(b->impl, glsl_vector_type(glsl_get_base_type(glsl_uintN_t_type(32)),
	    value->num_components * (value->bit_size == 64 ? 2 : 1)), "mine");
	nir_def *words[NIR_MAX_VEC_COMPONENTS * 2], *read[NIR_MAX_VEC_COMPONENTS * 2], *was;
	unsigned n = pvr_simd_apart(b, value, words);
	struct pvr_simd_turns t;

	nir_store_var(b, mine, nir_vec(b, words, n), nir_component_mask(n));
	t = pvr_simd_turns(s);
	was = nir_load_var(b, mine);
	for (unsigned i = 0; i < n; i++) {
		read[i] = nir_bcsel(b, nir_ieq(b, number, t.number), pvr_simd_numbered(s, words[i], t.number), nir_channel(b, was, i));
	}
	nir_store_var(b, mine, nir_vec(b, read, n), nir_component_mask(n));
	pvr_simd_turns_end(s, &t);
	was = nir_load_var(b, mine);
	for (unsigned i = 0; i < n; i++) {
		read[i] = nir_channel(b, was, i);
	}
	return pvr_simd_whole(b, value, read);
}

/* whether what number `turn` has counts for an instance */
static nir_def *
pvr_simd_counts(struct pvr_simd *s, const nir_intrinsic_instr *in, nir_def *turn)
{
	nir_builder *b = &s->b;
	unsigned cluster;

	switch (in->intrinsic) {
	case nir_intrinsic_inclusive_scan: return nir_uge(b, s->lane, turn);
	case nir_intrinsic_exclusive_scan: return nir_ult(b, turn, s->lane);
	default: break;
	}
	cluster = nir_intrinsic_cluster_size(in);
	if (cluster == 0 || cluster >= s->width) {
		return nir_imm_true(b);
	}
	return nir_ult_imm(b, nir_ixor(b, s->lane, turn), cluster);
}

/*
 * One component of a reduction or a scan. Those that do not go on here read as 0, and that has to change nothing: so the
 * words go through the registers with the operation's own `nothing` taken out of them bit by bit, and it is put back.
 */
static nir_def *
pvr_simd_reduce(struct pvr_simd *s, const nir_intrinsic_instr *in, nir_def *value)
{
	nir_builder *b = &s->b;
	nir_op op = nir_intrinsic_reduction_op(in);
	unsigned bits = value->bit_size;
	nir_def *none = nir_build_imm(b, 1, bits, &(nir_const_value){ .u64 = nir_const_value_as_uint(nir_alu_binop_identity(op, bits), bits) });
	nir_variable *sum = nir_local_variable_create(b->impl, glsl_uintN_t_type(bits), "sum");
	nir_def *was, *one;
	struct pvr_simd_turns t;

	/* a quad's are all in it */
	if (s->seen != NULL && !(in->intrinsic == nir_intrinsic_reduce && nir_intrinsic_cluster_size(in) == PVR_QUAD)) {
		value = nir_bcsel(b, s->seen, value, none);
	}
	value = nir_ixor(b, value, none);
	nir_store_var(b, sum, none, 1);
	t = pvr_simd_turns(s);
	was = nir_load_var(b, sum);
	one = nir_ixor(b, pvr_simd_read(s, value, NULL, t.number), none);
	nir_store_var(b, sum, nir_bcsel(b, pvr_simd_counts(s, in, t.number), nir_build_alu2(b, op, was, one), was), 1);
	pvr_simd_turns_end(s, &t);
	return nir_load_var(b, sum);
}

static nir_def *
pvr_simd_reduce_all(struct pvr_simd *s, const nir_intrinsic_instr *in)
{
	nir_builder *b = &s->b;
	nir_def *value = in->src[0].ssa, *all[NIR_MAX_VEC_COMPONENTS];
	bool truth = value->bit_size == 1;

	for (unsigned i = 0; i < value->num_components; i++) {
		all[i] = nir_channel(b, value, i);
		all[i] = pvr_simd_reduce(s, in, truth ? nir_b2i32(b, all[i]) : all[i]);
		all[i] = truth ? nir_ine_imm(b, all[i], 0) : all[i];
	}
	return nir_vec(b, all, value->num_components);
}

/* a bit for each with `is` set, from bit 0 on */
static nir_def *
pvr_simd_ballot(struct pvr_simd *s, const nir_intrinsic_instr *in)
{
	nir_builder *b = &s->b;
	nir_variable *mask = nir_local_variable_create(b->impl, glsl_uint_type(), "mask");
	nir_def *is = in->src[0].ssa, *all[NIR_MAX_VEC_COMPONENTS], *bit;
	struct pvr_simd_turns t;

	nir_store_var(b, mask, nir_imm_int(b, 0), 1);
	bit = nir_b2i32(b, pvr_simd_seen(s, is));
	t = pvr_simd_turns(s);
	nir_store_var(b, mask, nir_ior(b, nir_load_var(b, mask), nir_ishl(b, pvr_simd_numbered(s, bit, t.number), t.number)), 1);
	pvr_simd_turns_end(s, &t);
	all[0] = nir_u2uN(b, nir_load_var(b, mask), in->def.bit_size);
	for (unsigned i = 1; i < in->def.num_components; i++) {
		all[i] = nir_imm_intN_t(b, 0, in->def.bit_size);
	}
	return nir_vec(b, all, in->def.num_components);
}

/* whether all of them have the same */
static nir_def *
pvr_simd_same(struct pvr_simd *s, const nir_intrinsic_instr *in)
{
	nir_builder *b = &s->b;
	nir_def *value = in->src[0].ssa, *first = pvr_simd_read(s, value, nir_imm_true(b), NULL);

	return pvr_simd_all(s, in->intrinsic == nir_intrinsic_vote_feq ? nir_ball(b, nir_feq(b, value, first)) : nir_ball(b, nir_ieq(b, value, first)));
}

static nir_def *
pvr_simd_made(struct pvr_simd *s, nir_intrinsic_instr *in)
{
	nir_builder *b = &s->b;
	nir_def *value = nir_intrinsic_infos[in->intrinsic].num_srcs > 0 ? in->src[0].ssa : NULL;
	nir_def *more = nir_intrinsic_infos[in->intrinsic].num_srcs > 1 ? in->src[1].ssa : NULL;

	switch (in->intrinsic) {
	case nir_intrinsic_load_subgroup_size:
		return nir_imm_int(b, PVR_SIMD_WIDTH);
	case nir_intrinsic_load_subgroup_invocation:
		return s->lane;
	case nir_intrinsic_load_subgroup_id:
		return nir_udiv_imm(b, nir_load_local_invocation_index(b), PVR_SIMD_WIDTH);
	case nir_intrinsic_load_num_subgroups: {
		nir_def *size = nir_load_workgroup_size(b);

		size = nir_imul(b, nir_imul(b, nir_channel(b, size, 0), nir_channel(b, size, 1)), nir_channel(b, size, 2));
		return nir_udiv_imm(b, nir_iadd_imm(b, size, PVR_SIMD_WIDTH - 1u), PVR_SIMD_WIDTH);
	}
	case nir_intrinsic_ballot: return pvr_simd_ballot(s, in);
	case nir_intrinsic_vote_any: return pvr_simd_any(s, value);
	case nir_intrinsic_vote_all: return pvr_simd_all(s, value);
	case nir_intrinsic_vote_ieq:
	case nir_intrinsic_vote_feq: return pvr_simd_same(s, in);
	case nir_intrinsic_elect: return nir_ieq(b, pvr_simd_first(s, s->lane, nir_imm_true(b)), s->lane);
	case nir_intrinsic_read_first_invocation: return pvr_simd_read(s, value, nir_imm_true(b), NULL);
	/* a number that is the same in a SIMD-group may be another one in the next */
	case nir_intrinsic_read_invocation: return pvr_simd_read(s, value, nir_ieq(b, s->lane, more), NULL);
	case nir_intrinsic_shuffle: return pvr_simd_shuffle(s, value, more);
	case nir_intrinsic_shuffle_xor: return pvr_simd_shuffle(s, value, nir_ixor(b, s->lane, more));
	case nir_intrinsic_shuffle_up: return pvr_simd_shuffle(s, value, nir_isub(b, s->lane, more));
	case nir_intrinsic_shuffle_down: return pvr_simd_shuffle(s, value, nir_iadd(b, s->lane, more));
	case nir_intrinsic_quad_broadcast: return pvr_simd_shuffle(s, value, nir_ior(b, nir_iand_imm(b, s->lane, ~3u), more));
	case nir_intrinsic_quad_swap_horizontal: return pvr_simd_shuffle(s, value, nir_ixor(b, s->lane, nir_imm_int(b, 1)));
	case nir_intrinsic_quad_swap_vertical: return pvr_simd_shuffle(s, value, nir_ixor(b, s->lane, nir_imm_int(b, 2)));
	case nir_intrinsic_quad_swap_diagonal: return pvr_simd_shuffle(s, value, nir_ixor(b, s->lane, nir_imm_int(b, 3)));
	case nir_intrinsic_reduce:
	case nir_intrinsic_inclusive_scan:
	case nir_intrinsic_exclusive_scan: return pvr_simd_reduce_all(s, in);
	default: return NULL;
	}
}

static bool
pvr_simd_is_one(nir_intrinsic_op op)
{
	switch (op) {
	case nir_intrinsic_load_subgroup_size:
	case nir_intrinsic_load_subgroup_invocation:
	case nir_intrinsic_load_subgroup_id:
	case nir_intrinsic_load_num_subgroups:
	case nir_intrinsic_ballot:
	case nir_intrinsic_vote_any:
	case nir_intrinsic_vote_all:
	case nir_intrinsic_vote_ieq:
	case nir_intrinsic_vote_feq:
	case nir_intrinsic_elect:
	case nir_intrinsic_read_first_invocation:
	case nir_intrinsic_read_invocation:
	case nir_intrinsic_shuffle:
	case nir_intrinsic_shuffle_xor:
	case nir_intrinsic_shuffle_up:
	case nir_intrinsic_shuffle_down:
	case nir_intrinsic_quad_broadcast:
	case nir_intrinsic_quad_swap_horizontal:
	case nir_intrinsic_quad_swap_vertical:
	case nir_intrinsic_quad_swap_diagonal:
	case nir_intrinsic_reduce:
	case nir_intrinsic_inclusive_scan:
	case nir_intrinsic_exclusive_scan:
		return true;
	default:
		return false;
	}
}

static unsigned
pvr_simd_instances(const nir_shader *nir)
{
	unsigned n = nir->info.workgroup_size[0] * nir->info.workgroup_size[1] * nir->info.workgroup_size[2];

	return nir->info.stage != MESA_SHADER_COMPUTE || nir->info.workgroup_size_variable || n > PVR_TASK ? PVR_TASK : n;
}

/* all there are first, and then one after the other: what is made in place of one has loops, and asks who it is again */
bool
pvr_nir_lower_simd(nir_shader *nir)
{
	nir_function_impl *impl = nir_shader_get_entrypoint(nir);
	struct pvr_simd s = { .b = nir_builder_create(impl) };
	unsigned instances = pvr_simd_instances(nir), n = 0, room = 0;
	nir_intrinsic_instr **all = NULL;

	nir_foreach_block(block, impl) {
		nir_foreach_instr(instr, block) {
			if (instr->type != nir_instr_type_intrinsic || !pvr_simd_is_one(nir_instr_as_intrinsic(instr)->intrinsic)) {
				continue;
			}
			if (n == room) {
				room = room != 0 ? 2 * room : 16;
				all = reralloc(NULL, all, nir_intrinsic_instr *, room);
			}
			all[n++] = nir_instr_as_intrinsic(instr);
		}
	}
	s.width = MIN2(instances, PVR_SIMD_WIDTH);
	s.groups = DIV_ROUND_UP(instances, PVR_SIMD_WIDTH);
	for (unsigned i = 0; i < n; i++) {
		s.b.cursor = nir_before_instr(&all[i]->instr);
		s.instance = nir_load_subgroup_invocation(&s.b);
		s.lane = nir_iand_imm(&s.b, s.instance, PVR_SIMD_WIDTH - 1u);
		s.group = nir_udiv_imm(&s.b, s.instance, PVR_SIMD_WIDTH);
		s.seen = nir->info.stage == MESA_SHADER_FRAGMENT ? nir_inot(&s.b, nir_is_helper_invocation(&s.b, 1)) : NULL;
		nir_def_replace(&all[i]->def, pvr_simd_made(&s, all[i]));
	}
	ralloc_free(all);
	return nir_progress(n != 0, impl, nir_metadata_none);
}
