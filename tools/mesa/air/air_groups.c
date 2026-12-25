/*
 * Copyright © 2026 Darwin on redwood contributors
 * SPDX-License-Identifier: MIT
 */

/* What the lanes of a SIMD group or a quad do together (air_intrinsics.c calls in here). */

#include "air_private.h"

#include <string.h>

/* air.simd_<what>, air.simd_prefix_{in,ex}clusive_<what> and air.quad_<what>: one operation over many lanes */
struct group_op {
   nir_op op;
   enum { GROUP_ALL, GROUP_BEFORE, GROUP_TO_HERE } scan;
   unsigned cluster; /* 4: a quad's; 0: the whole group's */
};

static bool
group_op(const char *name, bool is_float, bool is_signed, struct group_op *out)
{
   static const struct {
      const char *name;
      nir_op fl, sig, uns; /* nir_num_opcodes: there is none */
      bool prefix;         /* Metal has the prefix forms of it too */
   } ops[] = {
      { "sum", nir_op_fadd, nir_op_iadd, nir_op_iadd, true },
      { "product", nir_op_fmul, nir_op_imul, nir_op_imul, true },
      { "min", nir_op_fmin, nir_op_imin, nir_op_umin, false },
      { "max", nir_op_fmax, nir_op_imax, nir_op_umax, false },
      { "and", nir_num_opcodes, nir_op_iand, nir_op_iand, false },
      { "or", nir_num_opcodes, nir_op_ior, nir_op_ior, false },
      { "xor", nir_num_opcodes, nir_op_ixor, nir_op_ixor, false },
   };

   *out = (struct group_op){ .scan = GROUP_ALL };
   if (!strncmp(name, "simd_prefix_exclusive_", 22)) {
      out->scan = GROUP_BEFORE;
      name += 22;
   } else if (!strncmp(name, "simd_prefix_inclusive_", 22)) {
      out->scan = GROUP_TO_HERE;
      name += 22;
   } else if (!strncmp(name, "quad_", 5)) {
      out->cluster = 4;
      name += 5;
   } else if (!strncmp(name, "simd_", 5)) {
      name += 5;
   } else {
      return false;
   }
   for (unsigned i = 0; i < ARRAY_SIZE(ops); i++) {
      if (!strcmp(name, ops[i].name) && (out->scan == GROUP_ALL || ops[i].prefix)) {
         out->op = is_float ? ops[i].fl : is_signed ? ops[i].sig : ops[i].uns;
         return out->op != nir_num_opcodes;
      }
   }
   return false;
}

/* air.{simd,quad}_shuffle_rotate_{up,down}(data, delta) and _shuffle_and_fill_{up,down}(data, filling, delta, modulo).
 *
 * The group falls into vectors of `modulo` lanes, and each of them moves by delta: down gives lane i what lane
 * i + delta had. What a vector lacks at its end is what `filling` has at its other one: the lowest delta lanes of it
 * for down, the topmost for up. A rotation is that with the data for its own filling and the whole group for a vector.
 * This is the Metal Shading Language Specification (2026-06-04), section 6.10.2 with its tables: with a modulo of 8 and
 * a delta of 2, lanes 6 and 7 of the shuffle down are fa and fb, lanes 14 and 15 fs and ft, `filling`'s 0, 1, 8 and 9.
 *
 * delta is the same in the whole group, so the lane that is read knows by itself which of the two to give.
 */
static bool
shifted_op(struct air_ctx *c, const struct air_inst *in, const char *op, nir_def *data)
{
   nir_builder *b = &c->b;
   bool fill = strstr(op, "_and_fill_") != NULL, down = strstr(op, "_down") != NULL;
   nir_def *more[3] = { NULL }; /* filling, delta, modulo; or delta */
   nir_def *lane = nir_load_subgroup_invocation(b);
   nir_def *wide = !strncmp(op, "quad_", 5) ? nir_imm_int(b, 4) : nir_load_subgroup_size(b);
   nir_def *delta, *last, *at, *from;

   for (unsigned i = 0; i < 3 && i + 2 < in->num_operands; i++)
      if (!(more[i] = air_get_ssa(c, in->operands[i + 2])))
         return false;
   delta = fill ? more[1] : more[0];
   if (!data || !delta)
      return air_error(c, "intrinsic: air.%s with %u arguments", op, in->num_operands - 1);
   delta = nir_u2u32(b, delta);
   if (fill && more[2])
      wide = nir_u2u32(b, more[2]);
   last = nir_iadd_imm(b, wide, -1);
   at = nir_iand(b, lane, last);
   if (fill)
      data = nir_bcsel(b, down ? nir_ult(b, at, delta) : nir_uge(b, at, nir_isub(b, wide, delta)), more[0], data);
   from = nir_iand(b, down ? nir_iadd(b, at, delta) : nir_isub(b, at, delta), last);
   from = nir_ior(b, nir_iand(b, lane, nir_inot(b, last)), from);
   air_set(c, &in->base, air_val_ssa(c, nir_shuffle(b, data, from)));
   return true;
}

/* air.quad_prefix_{in,ex}clusive_{sum,product}: over the lanes of the quad that are going, in front of this one (and with it).
 * NIR's scans have no clusters: the three (four) values are fetched and those that count are put together. */
static bool
quad_scan_op(struct air_ctx *c, const struct air_inst *in, const char *op, nir_def *data)
{
   nir_builder *b = &c->b;
   const bool is_float = air_type_is_float(air_type_scalar(in->base.type)), product = strstr(op, "_product") != NULL;
   const bool inclusive = strstr(op, "_inclusive_") != NULL;
   const nir_op how = product ? (is_float ? nir_op_fmul : nir_op_imul) : is_float ? nir_op_fadd : nir_op_iadd;
   nir_def *lane = nir_iand_imm(b, nir_load_subgroup_invocation(b), 3);
   nir_def *going = nir_reduce(b, nir_ishl(b, nir_imm_int(b, 1), lane), .cluster_size = 4, .reduction_op = nir_op_ior);
   nir_def *r = nir_replicate(b, is_float ? nir_imm_floatN_t(b, product, data->bit_size) : nir_imm_intN_t(b, product, data->bit_size),
                              data->num_components);

   for (unsigned k = 0; k < 4; k++) {
      nir_def *before = inclusive ? nir_uge_imm(b, lane, k) : nir_ugt_imm(b, lane, k);
      nir_def *counts = nir_iand(b, before, nir_test_mask(b, going, 1u << k));
      r = nir_bcsel(b, counts, nir_build_alu2(b, how, r, nir_quad_broadcast(b, data, nir_imm_int(b, k))), r);
   }
   air_set(c, &in->base, air_val_ssa(c, r));
   return true;
}

/* air.simd_* and air.quad_*: Metal's cross-lane operations.
 *
 * THE SIMD-GROUP HERE IS THE IMPLEMENTATION'S, NOT A 32-LANE ONE, and that is
 * the only way these can be translated honestly. Metal does not fix the width
 * -- a shader asks for it with air.get_simd_width (this file answers with
 * nir_load_subgroup_size) and a host asks MTLComputePipelineState for
 * threadExecutionWidth -- and it is 32 on every Apple GPU, which is why a
 * shader compiled for one may have the number built into it. This hardware's
 * is 64 or 128: `threadsize_base` is 64 for the A635 this port targets and ir3
 * doubles it per variant in the compute and fragment stages
 * (ir3_shader_get_subgroup_size, IR3_SINGLE_OR_DOUBLE).
 *
 * So the width a translated shader is TOLD and the width its votes are taken
 * over are the same number, whatever that number is: a shader that reads
 * air.get_simd_width and works from it is right, and a shader with 32 written
 * into it is wrong -- as it would be on any Metal implementation whose
 * SIMD-group is not 32 wide. Each of these leaves a note saying so, because it
 * is a thing the hardware cannot do exactly rather than a thing this frontend
 * chose.
 *
 * One more thing decides whether that consistency holds, and it is a property
 * of the GPU and not of this file: ir3 declares a fragment or vertex
 * subgroup to be ONE LANE and lowers a vote to its own argument on a device
 * without `has_getfiberid` (ir3_nir.c: `options.subgroup_size = 1`,
 * `lower_vote_trivial`). The A635 has it -- it is an a6xx gen4, and
 * freedreno_devices.py sets the flag for gen4 and above -- so the votes here
 * are real in every stage, and air.get_simd_width answers with the real width
 * in the same stages. On an a6xx below gen4 both would read 1, which is still
 * self-consistent and still not Metal's 32.
 *
 * air.simd_ballot is a 64-bit mask with one bit per lane, and it is exact
 * only while a group has at most 64 lanes. That is the driver's to promise,
 * not this frontend's: hakios-metal builds every variant with zeroed
 * shader_options, IR3_SINGLE_ONLY, so ir3 never doubles the threadsize and a
 * group is threadsize_base, 64 lanes, in every stage -- the execution width
 * the device reports. A driver that lets ir3 run 128 would get the low half
 * of the mask; the note below says so where it is emitted.
 *
 * The QUAD operations are a different matter and are exact: a quad is four
 * consecutive lanes on both machines -- it is what a fragment derivative is
 * computed over -- so a swap inside one has the same meaning whatever the
 * SIMD-group's width is, and nir_lower_subgroups leaves the quad intrinsics
 * alone for ir3 (no lower_quad, and lower_vote_trivial does not reach them).
 */
bool
air_group_op(struct air_ctx *c, const struct air_inst *in, const struct air_name *n,
             bool *handled)
{
   const char *op = n->part[0];

   /* THE NAME IS DECIDED BEFORE AN ARGUMENT IS TOUCHED, which is the same rule
    * math_op states above it and fc_defined_op exists for -- and getting it
    * wrong here cost 46 modules of the 456 for the length of one commit. This
    * function used to resolve its first argument before asking whether the
    * name was one of its own, and every texture operation passes a texture
    * HANDLE as that argument: air.sample_texture_2d came back "instruction: a
    * pointer where a number belongs", which reads like a broken module and
    * names no operation at all. The count was the only visible symptom and it
    * was briefly attributed to somebody else's commit.
    */
   if (strncmp(op, "simd_", 5) && strncmp(op, "quad_", 5) &&
       strcmp(op, "get_sample_position") && strcmp(op, "is_uniform")) {
      *handled = false;
      return true;
   }
   *handled = true;

   if (!strcmp(op, "simd_is_helper_thread") || !strcmp(op, "quad_is_helper_thread")) {
      /* Exact, and width-independent: a helper thread is one whose results
       * are discarded, which is a property of the thread and not of a group.
       * ir3 runs nir_lower_is_helper_invocation itself, and this is the other
       * half of the discard above -- a demoted lane must answer yes here.
       */
      if (c->nir->info.stage != MESA_SHADER_FRAGMENT)
         return air_error(c, "intrinsic: air.simd_is_helper_thread in a %s shader "
                             "(there are no helper threads outside the fragment "
                             "stage)", mesa_shader_stage_name(c->nir->info.stage));
      air_set(c, &in->base, air_val_ssa(c, nir_is_helper_invocation(&c->b, 1)));
      return true;
   }

   nir_def *a0 = in->num_operands > 1 ? air_get_ssa(c, in->operands[1]) : NULL;
   if (in->num_operands > 1 && !a0)
      return false;

   if (!strcmp(op, "simd_ballot")) {
      /* Resident Evil 4's culling passes elect a lane with it (a ballot of the
       * live lanes, then a popcount of the ones below this lane) */
      if (!a0 || a0->bit_size != 1 || in->base.type->kind != AIR_TYPE_INT ||
          in->base.type->bits != 64)
         return air_error(c, "intrinsic: air.simd_ballot of something other than a "
                             "bool into a 64-bit mask");
      air_note(c, "air.simd_ballot is a mask of the SIMD group this implementation "
                  "has, 64 lanes when the driver keeps ir3 to its single threadsize "
                  "(hakios-metal does), not Metal's 32: a shader that truncates it to "
                  "32 bits and indexes it by lane & 31 sees two groups of 32 in it");
      air_set(c, &in->base, air_val_ssa(c, nir_ballot(&c->b, 1, 64, a0)));
      return true;
   }

   if (!strcmp(op, "simd_active_threads_mask")) {
      air_set(c, &in->base, air_val_ssa(c, nir_ballot(&c->b, 1, air_nir_bit_size(c, in->base.type), nir_imm_true(&c->b))));
      return true;
   }

   if (!strcmp(op, "simd_all") || !strcmp(op, "simd_any")) {
      bool all = !strcmp(op, "simd_all");
      air_note(c, "air.%s is taken over the SIMD group this implementation has, "
                  "which is not Metal's 32 lanes: ir3 runs 64 or 128 of them on this "
                  "hardware. air.get_simd_width answers with the same number, so a "
                  "shader that reads it is right and one with 32 built into it is not",
               n->part[0]);
      air_set(c, &in->base,
              air_val_ssa(c, all ? nir_vote_all(&c->b, 1, a0)
                                 : nir_vote_any(&c->b, 1, a0)));
      return true;
   }

   /* air.is_uniform (Metal's simd_is_uniform, mediaserverd's CNN kernels): whether
    * every active lane holds the same value -- NIR's vote_ieq / vote_feq, over the
    * group this hardware has (the note above). A 16-bit value is widened first,
    * which keeps equality as it was.
    */
   if (!strcmp(op, "is_uniform")) {
      if (!a0)
         return air_error(c, "intrinsic: air.is_uniform with no value");
      const bool fl = n->num > 1 && n->part[1][0] == 'f';
      nir_def *v = a0->bit_size < 32 ? (fl ? nir_f2f32(&c->b, a0) : nir_u2u32(&c->b, a0)) : a0;
      air_set(c, &in->base, air_val_ssa(c, fl ? nir_vote_feq(&c->b, 1, v) : nir_vote_ieq(&c->b, 1, v)));
      return true;
   }

   if (!strcmp(op, "simd_broadcast_first")) {
      air_note(c, "air.%s reads the first active lane of the SIMD group this "
                  "implementation has, which is not Metal's 32 lanes -- the value is "
                  "the same one Metal would give wherever it is uniform across the "
                  "group, and another lane's where it is not", n->part[0]);
      air_set(c, &in->base, air_val_ssa(c, nir_read_first_invocation(&c->b, a0)));
      return true;
   }

   if (!strcmp(op, "simd_shuffle")) {
      nir_def *lane = air_get_ssa(c, in->operands[2]);
      if (!lane)
         return false;
      air_note(c, "air.%s takes its lane number in the SIMD group this "
                  "implementation has, which is not Metal's 32 lanes", n->part[0]);
      air_set(c, &in->base,
              air_val_ssa(c, nir_shuffle(&c->b, a0, nir_u2u32(&c->b, lane))));
      return true;
   }

   if (!strcmp(op, "simd_is_first")) {
      /* simd_is_first(): true in exactly one lane of the SIMD group, the
       * lowest-numbered ACTIVE one. NIR's `elect` is that operation and
       * nothing else -- it is SPIR-V's OpGroupNonUniformElect -- and ir3 emits
       * it directly (nir_intrinsic_elect in ir3_compiler_nir.c), with no
       * lowering in between to disagree with.
       *
       * This is one of the few cross-lane operations whose MEANING does not
       * depend on the group's width: "the first active lane" is the first
       * active lane at 32, 64 or 128. What does depend on the width is what
       * the shader then does with it, and in the two corpus modules that call
       * this the dependence is total: CMISharpnessScore::sumScoreStep{1,2}
       * elect one lane per SIMD-group to write that group's air.simd_sum into
       * `simdGroupSums`, a threadgroup array declared `[32 x float]` and
       * indexed by the SIMD-group's index in the threadgroup, and then read
       * back at `simd_lane_id`. At 64 lanes that read is past the end of the
       * array. So translating this operation makes those two modules COMPILE
       * and does not make them right, and the note says which.
       *
       * The reading "lane 0" would agree with `elect` on every case those two
       * modules can produce, because both calls sit in reconvergent control
       * flow where lane 0 is active -- which is exactly the kind of test that
       * passes for the wrong reason. The reason to prefer `elect` is not the
       * corpus: it is that Apple's own header gates the function on
       * __HAVE_SIMDGROUP_IS_FIRST__ beside simd_is_helper_thread, whose whole
       * subject is which lanes are live, and that a lane-0 reading would need
       * air.get_simd_lane_id, which the operation does not take.
       */
      /* NO SEMICOLON IN A NOTE. air2nir's --report joins the notes of a module
       * with `;` and corpus.py splits them on it, so a note with one in it
       * arrives in the report as two rows, the second of them starting
       * mid-sentence. Found by reading the report after adding this one.
       */
      air_note(c, "air.simd_is_first elects one lane of the SIMD group this "
                  "implementation has, which is not Metal's 32 lanes: ir3 runs 64 or "
                  "128 of them on this hardware. The election itself is exact at any "
                  "width, but a shader that sizes a per-SIMD-group array at 32, or "
                  "indexes one by air.get_simd_lane_id, is relying on the width and is "
                  "wrong here however this operation is translated");
      air_set(c, &in->base, air_val_ssa(c, nir_elect(&c->b, 1)));
      return true;
   }

   if (!strcmp(op, "simd_broadcast")) {
      /* simd_broadcast(data, lane): the value held by one named lane, given to
       * every lane. NIR's read_invocation, which is the same operation; ir3
       * lowers it to read_invocation_cond_ir3 (lower_read_invocation_to_cond)
       * rather than refusing it.
       */
      nir_def *lane = air_get_ssa(c, in->operands[2]);
      if (!lane)
         return false;
      air_note(c, "air.%s takes its lane number in the SIMD group this "
                  "implementation has, which is not Metal's 32 lanes", n->part[0]);
      air_set(c, &in->base,
              air_val_ssa(c, nir_read_invocation(&c->b, a0,
                                                 nir_u2u32(&c->b, lane))));
      return true;
   }

   if (!strcmp(op, "simd_shuffle_up") || !strcmp(op, "simd_shuffle_down") ||
       !strcmp(op, "simd_shuffle_xor")) {
      /* simd_shuffle_{up,down,xor}(data, delta): the value held by the lane
       * `lane - delta`, `lane + delta` or `lane ^ delta`. NIR has all three
       * with the same definition, and in both languages the result is
       * UNDEFINED when the computed lane is outside the group -- SPIR-V's
       * OpGroupNonUniformShuffle{Up,Down,Xor} say so and Metal says so -- so
       * the pair agrees on the defined cases and neither promises anything
       * about the rest. That is why these three are translated and
       * air.simd_shuffle_and_fill_* below is not.
       *
       * THE WIDTH IS WORSE HERE THAN FOR A VOTE, and the note says so. A
       * reduction written as a shuffle ladder -- deltas 16, 8, 4, 2, 1 -- puts
       * the sum of lanes 0..31 in lane 0 whatever the group's width is, because
       * lane 0 never reads above lane 31; but every OTHER lane of a 64- or
       * 128-wide group reads across the 32-lane window the shader believes in,
       * so a shader that uses more than lane 0's answer gets a different number
       * here than on an Apple GPU. Which of the two it is cannot be decided by
       * this function: it is a property of the shader.
       */
      nir_def *delta = air_get_ssa(c, in->operands[2]);
      if (!delta)
         return false;
      delta = nir_u2u32(&c->b, delta);
      air_note(c, "air.%s steps by lanes of the SIMD group this implementation has, "
                  "which is not Metal's 32 lanes: ir3 runs 64 or 128 of them on this "
                  "hardware, so a lane whose source is outside Apple's 32-lane window "
                  "reads a real neighbour here where Metal leaves it undefined",
               n->part[0]);
      nir_def *r = !strcmp(op, "simd_shuffle_up")
                      ? nir_shuffle_up(&c->b, a0, delta)
                      : !strcmp(op, "simd_shuffle_down")
                           ? nir_shuffle_down(&c->b, a0, delta)
                           : nir_shuffle_xor(&c->b, a0, delta);
      air_set(c, &in->base, air_val_ssa(c, r));
      return true;
   }

   if (strstr(op, "_shuffle_and_fill_") || strstr(op, "_shuffle_rotate_"))
      return shifted_op(c, in, op, a0);

   if (!strcmp(op, "quad_shuffle") || !strcmp(op, "quad_broadcast")) {
      /* Apple's two names for one operation, and the header says so:
       * metal_quadgroup declares `quad_shuffle(T data, ushort quad_lane_id)`
       * and `quad_broadcast(T data, ushort broadcast_lane_id)` -- an absolute
       * lane WITHIN the quad in both cases. NIR's quad_broadcast is that, and
       * it is exact at any SIMD-group width because a quad is four consecutive
       * lanes on both machines.
       *
       * NIR inherits SPIR-V's requirement that the index be uniform across the
       * quad, and so does Metal's own quad_broadcast; `quad_shuffle` is the
       * name for the non-uniform reading, which is why both are here and only
       * a constant or a quad-uniform index is honest. Nothing enforces that:
       * the index is not inspected, because a value this frontend cannot prove
       * uniform is not a value it can prove non-uniform either, and refusing
       * every non-constant index would refuse the uniform ones with it.
       */
      nir_def *lane = air_get_ssa(c, in->operands[2]);
      if (!lane)
         return false;
      air_set(c, &in->base,
              air_val_ssa(c, nir_quad_broadcast(&c->b, a0, nir_u2u32(&c->b, lane))));
      return true;
   }

   if (!strcmp(op, "quad_shuffle_down") || !strcmp(op, "quad_shuffle_up")) {
      /* quad_shuffle_{down,up}(data, delta): the lane `delta` along inside the
       * quad, undefined when that leaves the quad. NIR has no quad-restricted
       * shuffle, so this is nir_shuffle_{down,up} over the SIMD group -- which
       * gives the same lane for every case the quad contains, and reads the
       * neighbouring quad for the cases Metal leaves undefined.
       *
       * That substitution is sound in exactly the way the `and_fill` one above
       * is not: there, the out-of-window case has a DEFINED result that this
       * would get wrong; here it has none, so a real neighbour's value is as
       * conforming as anything else. What it is not is identical to Apple's
       * hardware, and a shader written against that hardware's actual
       * behaviour out of range would differ -- which no reading of the bitcode
       * can detect, so it is a note and not a check.
       */
      nir_def *delta = air_get_ssa(c, in->operands[2]);
      if (!delta)
         return false;
      delta = nir_u2u32(&c->b, delta);
      air_note(c, "air.%s is emitted as a SIMD-group shuffle, which agrees with it "
                  "inside the quad and reads the neighbouring quad where Metal leaves "
                  "the result undefined", n->part[0]);
      air_set(c, &in->base,
              air_val_ssa(c, !strcmp(op, "quad_shuffle_down")
                                ? nir_shuffle_down(&c->b, a0, delta)
                                : nir_shuffle_up(&c->b, a0, delta)));
      return true;
   }

   if (!strcmp(op, "quad_shuffle_xor")) {
      /* quad_shuffle_xor(data, mask) hands each lane the value of the lane
       * whose number is its own exclusive-ored with the mask. Within a quad
       * that is one of three fixed swaps, which is exactly the three NIR has:
       * 1 swaps the two columns, 2 the two rows, 3 the diagonal. A mask of 0
       * is the identity.
       *
       * A mask that is 4 or more leaves the quad, where Metal's own definition
       * stops: a constant one is refused. One that is only known at run time is
       * a shuffle whose lane stays in the quad whatever the mask is.
       */
      nir_def *mask = air_get_ssa(c, in->operands[2]);
      if (!mask)
         return false;
      if (!nir_src_is_const(nir_src_for_ssa(mask))) {
         mask = nir_iand_imm(&c->b, nir_u2u32(&c->b, mask), 3);
         air_set(c, &in->base, air_val_ssa(c, nir_shuffle(&c->b, a0, nir_ixor(&c->b, nir_load_subgroup_invocation(&c->b), mask))));
         return true;
      }
      uint64_t m = nir_src_as_uint(nir_src_for_ssa(mask));
      switch (m) {
      case 0: air_set(c, &in->base, air_val_ssa(c, a0)); return true;
      case 1: air_set(c, &in->base,
                      air_val_ssa(c, nir_quad_swap_horizontal(&c->b, a0)));
              return true;
      case 2: air_set(c, &in->base,
                      air_val_ssa(c, nir_quad_swap_vertical(&c->b, a0)));
              return true;
      case 3: air_set(c, &in->base,
                      air_val_ssa(c, nir_quad_swap_diagonal(&c->b, a0)));
              return true;
      default:
         return air_error(c, "intrinsic: air.%s with mask %u, which leaves the quad",
                          n->part[0], (unsigned)m);
      }
   }

   if (!strcmp(op, "quad_all") || !strcmp(op, "quad_any")) {
      air_set(c, &in->base,
              air_val_ssa(c, nir_reduce(&c->b, a0, .cluster_size = 4,
                                        .reduction_op = !strcmp(op, "quad_all") ? nir_op_iand : nir_op_ior)));
      return true;
   }

   if (!strcmp(op, "quad_active_threads_mask") || !strcmp(op, "quad_ballot")) {
      nir_def *own = nir_ishl(&c->b, nir_imm_int(&c->b, 1), nir_iand_imm(&c->b, nir_load_subgroup_invocation(&c->b), 3));
      if (a0)
         own = nir_bcsel(&c->b, a0, own, nir_imm_int(&c->b, 0));
      own = nir_reduce(&c->b, own, .cluster_size = 4, .reduction_op = nir_op_ior);
      air_set(c, &in->base, air_val_ssa(c, nir_u2uN(&c->b, own, air_nir_bit_size(c, in->base.type))));
      return true;
   }

   if (!strncmp(op, "quad_prefix_", 12) && a0)
      return quad_scan_op(c, in, op, a0);

   if (!strcmp(op, "quad_is_first") || !strcmp(op, "quad_broadcast_first")) {
      /* the first active lane of the quad is the least of their numbers */
      nir_def *lane = nir_iand_imm(&c->b, nir_load_subgroup_invocation(&c->b), 3);
      nir_def *first = nir_reduce(&c->b, lane, .cluster_size = 4, .reduction_op = nir_op_umin);
      air_set(c, &in->base,
              air_val_ssa(c, a0 ? nir_quad_broadcast(&c->b, a0, first) : nir_ieq(&c->b, lane, first)));
      return true;
   }

   struct group_op group;
   bool is_float = air_type_is_float(air_type_scalar(in->base.type));
   /* the sign of an integer operation is the last-but-one part: air.simd_min.s.i32 */
   bool is_signed = n->num < 3 || !strcmp(n->part[1], "s");
   if (a0 && group_op(op, is_float, is_signed, &group)) {
      /* A REDUCTION OVER THE SIMD GROUP, given to every lane. NIR's reduce with
       * cluster_size 0 is that, and ir3 has it (nir_intrinsic_reduce in
       * ir3_compiler_nir.c, emit_intrinsic_reduce) and splits a vector into
       * scalars on the way (nir_lower_subgroups with lower_to_scalar). The
       * prefix scans are nir_exclusive_scan and nir_inclusive_scan, and a quad's
       * reduction is NIR's with a cluster of four.
       *
       * Of the image's 10 242 modules, 9 call air.simd_sum, 4 air.simd_max, 3
       * air.simd_min and 2 air.simd_prefix_exclusive_sum. The others are called
       * by nothing of Apple's here: they are for the shaders of apps, and no
       * module says more about them than Metal's own specification does.
       *
       * What no amount of this can be checked against: a float reduction has no
       * defined order in Metal or in NIR, so a sum over the group is not a
       * number any reference can predict bit-exactly, on the phone or
       * anywhere. Min and max are better off -- they are order-independent for
       * every input that is not a NaN -- and the prefix sum is worse, because
       * it is an order written into the operation's name over a group whose
       * width is the hardware's.
       */
      if (group.cluster == 0)
         air_note(c, "air.%s is taken over the SIMD group this implementation has, which "
                     "is not Metal's 32 lanes: ir3 runs 64 or 128 of them on this "
                     "hardware, so the result is a reduction over more lanes than the "
                     "shader was compiled for", op);
      nir_def *r = group.scan == GROUP_BEFORE    ? nir_exclusive_scan(&c->b, a0, .reduction_op = group.op)
          : group.scan == GROUP_TO_HERE ? nir_inclusive_scan(&c->b, a0, .reduction_op = group.op)
                                        : nir_reduce(&c->b, a0, .reduction_op = group.op, .cluster_size = group.cluster);
      air_set(c, &in->base, air_val_ssa(c, r));
      return true;
   }

   /* air.get_sample_position(index, 0): the position of one sample within the
    * pixel, which the hardware's sample pattern decides.
    *
    * REFUSED BY NAME, and the reason is half a pixel. NIR has the operation
    * and the Adreno has the instruction -- nir_load_sample_pos_from_id, which
    * ir3 emits as RGETPOS -- but that intrinsic's convention is an OFFSET
    * from the pixel's centre, in [-0.5, 0.5]: ir3's own lowering of
    * gl_SamplePosition adds (0.5, 0.5) to it and cites the dEQP case that
    * fixes the difference (ir3_nir_lower_load_barycentric_at_sample.c).
    * Metal's convention is not stated by anything on this machine -- not by
    * the metal_graphics header on the device, which only names the function
    * and its MSL section, and not by any string in the compiler libraries --
    * and the two readings differ by exactly half a pixel, which is the kind
    * of wrongness that looks like a slightly soft image rather than like a
    * bug. 4 of Resident Evil 4's 7 879 modules call it, and the way to settle
    * it is a measurement on the phone (draw one multisampled pixel, read the
    * positions back) rather than a choice made here.
    */
   if (!strcmp(op, "get_sample_position"))
      return air_error(c, "intrinsic: air.%s -- NIR's sample position is an offset "
                          "from the pixel centre and Metal's convention is not "
                          "attested anywhere on this machine; the two differ by half "
                          "a pixel, so this is left to a measurement", n->part[0]);

   *handled = false;
   return true;
}
