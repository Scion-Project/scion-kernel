/*
 * Copyright © 2026 Darwin on redwood contributors
 * SPDX-License-Identifier: MIT
 */

/* The arithmetic only a few shaders ask for, under LLVM's names and Apple's: air_intrinsics.c asks here before it gives up. */

#include "air_private.h"

#include <math.h>
#include <string.h>

/* bits the other way round in the value's own width; NIR has it for 32 */
nir_def *
air_reverse_bits(nir_builder *b, nir_def *x)
{
   const unsigned bits = x->bit_size;

   if (bits >= 32)
      return nir_bitfield_reverse(b, x);
   return nir_u2uN(b, nir_ushr_imm(b, nir_bitfield_reverse(b, nir_u2u32(b, x)), 32 - bits), bits);
}

/* llvm.fshl and llvm.fshr: a and b next to each other, moved by `by` modulo their width, the upper (lower) half of it.
 * One place is moved apart from the rest, so that a move by nothing needs no case of its own. */
static nir_def *
funnel(nir_builder *b, nir_def *hi, nir_def *lo, nir_def *by, bool left)
{
   const unsigned bits = hi->bit_size;
   nir_def *rest;

   by = nir_iand_imm(b, nir_u2u32(b, by), bits - 1);
   rest = nir_ixor(b, by, nir_imm_int(b, bits - 1));
   if (left)
      return nir_ior(b, nir_ishl(b, hi, by), nir_ushr(b, nir_ushr_imm(b, lo, 1), rest));
   return nir_ior(b, nir_ishl(b, nir_ishl_imm(b, hi, 1), rest), nir_ushr(b, lo, by));
}

static nir_def *
swap_bytes(nir_builder *b, nir_def *x)
{
   const unsigned bits = x->bit_size;
   nir_def *r = nir_imm_intN_t(b, 0, bits);

   for (unsigned at = 0; at < bits; at += 8)
      r = nir_ior(b, r, nir_ishl_imm(b, nir_iand_imm(b, nir_ushr_imm(b, x, at), 0xff), bits - 8 - at));
   return r;
}

bool
air_more_llvm_op(struct air_ctx *c, const struct air_inst *in, const char *name)
{
   static const struct {
      const char *name;
      enum { FSHL, FSHR, REVERSE, BSWAP, POPCOUNT, ALU } what;
      nir_op op; /* ALU: of all arguments NIR's has (llvm.abs has one more, whether the least number may come) */
   } ops[] = {
      { "llvm.fshl.", FSHL }, { "llvm.fshr.", FSHR }, { "llvm.bitreverse.", REVERSE }, { "llvm.bswap.", BSWAP },
      { "llvm.ctpop.", POPCOUNT },
      /* the one of the two that is a number, as NIR's */
      { "llvm.minnum.", ALU, nir_op_fmin }, { "llvm.maxnum.", ALU, nir_op_fmax },
      { "llvm.abs.", ALU, nir_op_iabs }, { "llvm.fma.", ALU, nir_op_ffma },
      { "llvm.uadd.sat.", ALU, nir_op_uadd_sat }, { "llvm.usub.sat.", ALU, nir_op_usub_sat },
      { "llvm.sadd.sat.", ALU, nir_op_iadd_sat }, { "llvm.ssub.sat.", ALU, nir_op_isub_sat },
   };
   nir_def *a[3] = { NULL }, *r = NULL;

   for (unsigned i = 0; i < ARRAY_SIZE(ops); i++) {
      if (strncmp(name, ops[i].name, strlen(ops[i].name)))
         continue;
      const unsigned want = ops[i].what == ALU ? nir_op_infos[ops[i].op].num_inputs : ops[i].what <= FSHR ? 3 : 1;
      if (in->num_operands < want + 1)
         break;
      for (unsigned k = 0; k < want; k++)
         if (!(a[k] = air_get_ssa(c, in->operands[k + 1])))
            return false;
      switch (ops[i].what) {
      case FSHL: r = funnel(&c->b, a[0], a[1], a[2], true); break;
      case FSHR: r = funnel(&c->b, a[0], a[1], a[2], false); break;
      case REVERSE: r = air_reverse_bits(&c->b, a[0]); break;
      case BSWAP: r = swap_bytes(&c->b, a[0]); break;
      case POPCOUNT: r = nir_u2uN(&c->b, nir_bit_count(&c->b, a[0]), a[0]->bit_size); break;
      case ALU: r = nir_build_alu(&c->b, ops[i].op, a[0], a[1], a[2], NULL); break;
      }
      air_set(c, &in->base, air_val_ssa(c, r));
      return true;
   }
   return air_error(c, "intrinsic: %s", name);
}

/* asinh, acosh, atanh and tanpi of a float, a half made one first: a square of it would have no room.
 * Next to nothing the logarithms have no low bits left, and there asinh(x) and atanh(x) are x (x +- x^3/6, x + x^3/3): the
 * place is sinh's in air_intrinsics.c. */
static nir_def *
area_function(nir_builder *b, const char *op, nir_def *x)
{
   nir_def *size = nir_fabs(b, x), *one = nir_imm_float(b, 1.0f), *r;

   if (!strcmp(op, "tanpi")) {
      /* one turn less is exact, and at its ends the cosine is a true zero */
      nir_def *part = nir_fsub(b, x, nir_fround_even(b, x)), *angle = nir_fmul_imm(b, part, M_PI);
      nir_def *under = nir_fsin(b, nir_fmul_imm(b, nir_fsub(b, nir_imm_float(b, 0.5f), nir_fabs(b, part)), M_PI));
      return nir_fdiv(b, nir_fsin(b, angle), under);
   }
   if (!strcmp(op, "acosh")) {
      r = nir_fsqrt(b, nir_fmul(b, nir_fsub(b, x, one), nir_fadd(b, x, one)));
      return nir_fmul_imm(b, nir_flog2(b, nir_fadd(b, x, r)), M_LN2);
   }
   if (!strcmp(op, "asinh")) {
      r = nir_fsqrt(b, nir_fadd(b, nir_fmul(b, size, size), one));
      r = nir_fmul_imm(b, nir_flog2(b, nir_fadd(b, size, r)), M_LN2);
   } else {
      r = nir_fmul_imm(b, nir_flog2(b, nir_fdiv(b, nir_fadd(b, one, size), nir_fsub(b, one, size))), 0.5 * M_LN2);
   }
   r = nir_bcsel(b, nir_flt_imm(b, x, 0.0), nir_fneg(b, r), r);
   return nir_bcsel(b, nir_flt_imm(b, size, 0x1p-12), x, r);
}

/* the mean of two whole numbers without room for the sum; `up`: a half is made one more */
static nir_def *
mean(nir_builder *b, nir_def *x, nir_def *y, bool is_signed, bool up)
{
   nir_def *half = nir_ixor(b, x, y);

   half = is_signed ? nir_ishr_imm(b, half, 1) : nir_ushr_imm(b, half, 1);
   return up ? nir_isub(b, nir_ior(b, x, y), half) : nir_iadd(b, nir_iand(b, x, y), half);
}

/* what is asked of the group rather than counted; NULL: something else */
static nir_def *
question(struct air_ctx *c, const struct air_inst *in, const char *op)
{
   nir_builder *b = &c->b;

   if (!strcmp(op, "get_simdgroup_size"))
      return nir_load_subgroup_size(b);
   if (!strcmp(op, "get_quadgroup_size"))
      return nir_imm_int(b, 4);
   if (!strcmp(op, "get_thread_index_in_simdgroup"))
      return nir_load_subgroup_invocation(b);
   if (!strcmp(op, "get_simdgroup_index_in_threadgroup"))
      return nir_load_subgroup_id(b);
   if (in->num_operands > 1) {
      /* along one side: the threads of a threadgroup, and which of the threadgroups this is */
      const bool size = !strcmp(op, "get_local_size");
      uint64_t side;
      if ((size || !strcmp(op, "get_group_id")) && air_const_uint(in->operands[1], &side) && side < 3)
         return nir_channel(b, size ? nir_load_workgroup_size(b) : nir_load_workgroup_id(b), side);
   }
   return NULL;
}

bool
air_more_op(struct air_ctx *c, const struct air_inst *in, const struct air_name *n, bool *handled)
{
   const char *op = !strncmp(n->part[0], "fast_", 5) ? n->part[0] + 5 : n->part[0];
   static const char *const areas[] = { "asinh", "acosh", "atanh", "tanpi" };
   /* air.max3.s.v2i32 */
   const bool is_signed = n->num < 3 || !strcmp(n->part[1], "s");
   nir_builder *b = &c->b;
   nir_def *a[3] = { NULL }, *r = question(c, in, op);
   unsigned want = 0;

   *handled = true;
   if (r) {
      air_set(c, &in->base, air_val_ssa(c, nir_u2uN(b, r, air_nir_bit_size(c, in->base.type))));
      return true;
   }
   for (unsigned i = 0; i < ARRAY_SIZE(areas); i++)
      want = !strcmp(op, areas[i]) ? 1 : want;
   if (!strcmp(op, "mul24") || !strcmp(op, "hadd") || !strcmp(op, "rhadd"))
      want = 2;
   else if (!strcmp(op, "min3") || !strcmp(op, "max3") || !strcmp(op, "mad24"))
      want = 3;
   if (want == 0 || in->num_operands <= want) {
      *handled = false;
      return true;
   }
   for (unsigned i = 0; i < want; i++)
      if (!(a[i] = air_get_ssa(c, in->operands[i + 1])))
         return false;
   if (want == 1) {
      r = nir_f2fN(b, area_function(b, op, nir_f2f32(b, a[0])), a[0]->bit_size);
   } else if (!strcmp(op, "mul24")) {
      /* of numbers that fit 24 bits, which is the shader's to see to: the product's lower 32 are those of any */
      r = nir_imul(b, a[0], a[1]);
   } else if (!strcmp(op, "mad24")) {
      r = nir_iadd(b, nir_imul(b, a[0], a[1]), a[2]);
   } else if (want == 2) {
      r = mean(b, a[0], a[1], is_signed, op[0] == 'r');
   } else {
      const nir_op two = op[1] == 'i' ? (is_signed ? nir_op_imin : nir_op_umin) : is_signed ? nir_op_imax : nir_op_umax;
      r = nir_build_alu2(b, two, nir_build_alu2(b, two, a[0], a[1]), a[2]);
   }
   air_set(c, &in->base, air_val_ssa(c, r));
   return true;
}

/* Which texel of a cube a read or a write means. Metal says the side after the coordinate and the cube of an array after that
 * (iOS 27.3's SceneKit: air.write_texture_cube.v4f16(ptr, <2 x i32> coordinate, i32 side, <4 x half> color, i32 level, i32 access)).
 * NIR has both in one number, six sides to a cube, as Vulkan's shaders count them. */
nir_def *
air_cube_texel(struct air_ctx *c, const struct air_inst *in, const struct air_name *n, unsigned *arg, nir_def *coord, bool array)
{
   nir_def *part[2] = { NULL, NULL };

   for (unsigned i = 0; i < 1u + array; i++) {
      part[i] = *arg < in->num_operands ? air_get_ssa(c, in->operands[(*arg)++]) : NULL;
      if (!part[i] || part[i]->num_components != 1 || coord->num_components != 2) {
         air_error(c, "intrinsic: air.%s without a side of a cube", n->part[0]);
         return NULL;
      }
      part[i] = nir_u2u32(&c->b, part[i]);
   }
   if (array)
      part[0] = nir_iadd(&c->b, nir_imul_imm(&c->b, part[1], 6), part[0]);
   return nir_vec3(&c->b, nir_channel(&c->b, coord, 0), nir_channel(&c->b, coord, 1), part[0]);
}
