/*
 * Copyright © 2026 Darwin on redwood contributors
 * SPDX-License-Identifier: MIT
 */

/* air.pack.* and air.unpack.*: a pixel in one word, as Metal's pack_float_to_* and unpack_*_to_float make it
 * (air_intrinsics.c calls in here). */

#include "air_private.h"
#include "nir_format_convert.h"

#include <string.h>

/* Fields of whole numbers that stand for 0..1 or -1..1.
 *
 * COMPONENT 0 IS AT BIT 0, and that is Apple's own answer rather than a
 * reading of the name. The module and its metadata fix the widths and
 * that the 6-bit field is in the middle; which end component 0 is at is
 * in neither, and the two readings exchange red and blue. A draw through
 * air_run cannot separate them either: the pack and the number read back
 * would both be ours. (docs/air.md 5e has what a draw on the DEVICE
 * could and could not say, which is not what the refusal here used to
 * claim.) What settles it is the lowering in AGXCompilerCore -- this
 * device's own, ios165/20F66__iPhone10,3_6 -- read as instructions:
 *
 *   AGCLLVMAirBuiltins::initializePackUnpackMap  0x1bbe5c0cc
 *     maps the name suffix "unorm.rgb565.v3f" to kind 2
 *   AGCLLVMAirBuiltins::buildPack                0x1bbe5be08
 *     kind 2 -> buildPackFormat(PackedType 0, normalized, unsigned)
 *   AGCLLVMTargetLowerer::buildPackFormat        0x1bbed0934
 *     PackedType 0..3 -> buildPackFloatFormat, which keeps the type
 *   AGCLLVMTargetLowerer::buildPackFloatFormat   0x1bbed3204
 *     indexes a 9-byte row of `formats` (0x1bbf1977f) by PackedType:
 *     one count byte, then four WIDTHS, then four SHIFTS. Row 0 is
 *     count 3, widths {5, 6, 5}, shifts {0, 5, 11}, and the loop is
 *     `acc |= packFromFloat(extractelement(v, i), width[i], shift[i])`
 *     from a constant 0, then truncateToSmall to the declared i16.
 *   AGCLLVMTargetLowerer::buildPackFromFloat     0x1bbed2e38
 *     fpext to f32; buildFClamp(0.0, 1.0), which for exactly those two
 *     bounds dispatches to buildSaturate (0x1bbe0e428); fmul by
 *     (1 << width) - 1; llvm.agx{1,2}.pack.rne.s32, whose prefix is the
 *     GPU generation's (Gen2's constructor stores agx1 and Gen3's agx2,
 *     both round to nearest even); shl by `shift`.
 *
 * THE SHIFTS ARE THE RUNNING SUM OF THE WIDTHS in all seven rows of that
 * table -- 565 {0,5,11}, 4444 {0,4,8,12}, 1555 {0,1,6,11},
 * 5551 {0,5,10,15}, rgb10 {0,10,20}, rgb10a2 {0,10,20,30} and a second
 * copy of that last layout, rows 5 and 6 being the float and the uint
 * variants of 1010102 -- so the fields are laid out from bit 0
 * upward in component order and the 565 row cannot be read the other way
 * round without breaking the six beside it. Each row's widths also sum
 * to its word: 16 for the four 16-bit ones, 30 and 32 for the others.
 *
 * The inverse lowering is the second witness, and it reads the same row
 * through the opposite argument order: buildUnpackFloatFormat
 * (0x1bbe001ec) hands buildUnpackToFloat (0x1bbed2c10) the SHIFT first
 * and the width second, where the pack side passes them the other way
 * round, and that callee begins with `lshr` by its first argument and
 * masks with (1 << width) - 1. A misreading of which byte-run of the row
 * is widths and which is shifts would have to survive both call sites.
 *
 * So, for i in 0..2 with width {5,6,5} and shift {0,5,11}:
 *    acc |= rne(saturate(f32(v[i])) * ((1 << width[i]) - 1)) << shift[i]
 *
 * In f32 and not in f16, because Apple extends first, and that is
 * measured and not asserted: 61 half values round differently if the
 * product is computed at f16, two of them are in intrincheck.py's pool
 * for this operation, and removing the extension here duly makes 2 of
 * its 24 cases differ. nir_fsat IS saturate and nir_fround_even IS
 * Apple's rne, so neither step here is an approximation of the one it
 * stands for.
 *
 * ROUND-TO-NEAREST-EVEN IS NOT OBSERVABLE at this width, which is worth
 * knowing rather than relying on: over all 65 536 half bit patterns the
 * only exactly half-way products are 0.5*31 = 15.5 and 0.5*63 = 31.5,
 * and nearest-even and half-away-from-zero both answer 16 and 32 there.
 * So no input this operation can be given separates Apple's rounding
 * mode from the other one, and it is spelled rne because that is what
 * Apple's code names. Truncation does differ, on 7 551 of them, and that
 * is the mistake the check can catch (tools/air/intrincheck.py, and
 * tools/air/pack565.ll for four colours readable by eye).
 *
 * rgb10a2 is the row {0,10,20,30} of the same table; iOS 27.3's camera (NRFV2) and ComputeGraph call it.
 */
struct pack_fields {
   const char *name;
   unsigned count;
   unsigned width[4];
};

static const struct pack_fields pack_fields[] = {
   { "rgb565", 3, { 5, 6, 5 } },
   { "rgb10a2", 4, { 10, 10, 10, 2 } },
};

static nir_def *
pack_one(nir_builder *b, nir_def *x, unsigned width, bool is_signed)
{
   const double most = (double)((1u << (width - is_signed)) - 1);

   x = is_signed ? nir_fmax(b, nir_fmin(b, x, nir_imm_float(b, 1.0f)), nir_imm_float(b, -1.0f)) : nir_fsat(b, x);
   x = nir_fround_even(b, nir_fmul_imm(b, x, most));
   return is_signed ? nir_iand_imm(b, nir_f2i32(b, x), (1u << width) - 1) : nir_f2u32(b, x);
}

static nir_def *
unpack_one(nir_builder *b, nir_def *word, unsigned width, unsigned shift, bool is_signed)
{
   const double most = (double)((1u << (width - is_signed)) - 1);

   if (is_signed)
      return nir_fmax(b, nir_fdiv_imm(b, nir_i2f32(b, nir_ibitfield_extract_imm(b, word, shift, width)), most),
                      nir_imm_float(b, -1.0f));
   return nir_fdiv_imm(b, nir_u2f32(b, nir_ubitfield_extract_imm(b, word, shift, width)), most);
}

static nir_def *
pack_by_fields(nir_builder *b, nir_def *x, const struct pack_fields *f, bool is_signed, bool pack)
{
   nir_def *part[4], *word = nir_imm_int(b, 0);
   unsigned shift = 0;

   for (unsigned i = 0; i < f->count; i++) {
      if (pack)
         word = nir_ior(b, word, nir_ishl_imm(b, pack_one(b, nir_channel(b, x, i), f->width[i], is_signed), shift));
      else
         part[i] = unpack_one(b, x, f->width[i], shift, is_signed);
      shift += f->width[i];
   }
   return pack ? word : nir_vec(b, part, f->count);
}

/* Those NIR has a whole function for: four bytes or two halves of a word, 0..1 or -1..1, component 0 in the low bits -- GLSL's
 * packUnorm4x8 and its kin (VideoToolbox's scaler, the live wallpaper's, writes its pixels so) -- and floats with a common
 * exponent or without a sign. */
static nir_def *
pack_by_nir(nir_builder *b, nir_def *x, const char *name, bool pack)
{
   if (!strcmp(name, "unorm4x8"))
      return pack ? nir_pack_unorm_4x8(b, x) : nir_unpack_unorm_4x8(b, x);
   if (!strcmp(name, "snorm4x8"))
      return pack ? nir_pack_snorm_4x8(b, x) : nir_unpack_snorm_4x8(b, x);
   if (!strcmp(name, "unorm2x16"))
      return pack ? nir_pack_unorm_2x16(b, x) : nir_unpack_unorm_2x16(b, x);
   if (!strcmp(name, "snorm2x16"))
      return pack ? nir_pack_snorm_2x16(b, x) : nir_unpack_snorm_2x16(b, x);
   if (!strcmp(name, "rgb9e5"))
      return pack ? nir_format_pack_r9g9b9e5(b, x) : nir_format_unpack_r9g9b9e5(b, x);
   if (!strcmp(name, "rg11b10f"))
      return pack ? nir_format_pack_11f11f10f(b, x) : nir_format_unpack_11f11f10f(b, x);
   return NULL;
}

bool
air_pack_op(struct air_ctx *c, const struct air_inst *in, const struct air_name *n)
{
   const bool pack = !strcmp(n->part[0], "pack");
   /* air.pack.unorm4x8.v4f32 or air.pack.unorm.rgb10a2.v4f32 */
   const char *name = n->num > 1 ? n->part[1] : "", *fields = n->num > 2 ? n->part[2] : "";
   const bool is_signed = !strcmp(name, "snorm"), alone = strcmp(name, "unorm") && !is_signed;
   nir_def *x = in->num_operands > 1 ? air_get_ssa(c, in->operands[1]) : NULL, *r = NULL;

   if (!x)
      return in->num_operands > 1 ? false : air_error(c, "intrinsic: air.%s without a value", n->part[0]);
   if (alone && !strcmp(fields, "srgb"))
      return air_error(c, "intrinsic: air.%s.%s.srgb, whose curve nobody has looked at", n->part[0], name);

   /* exact: a pack is a bit pattern, not a shader's arithmetic, and fast math has no business reassociating the one multiply
    * it contains. In 32 bits, because Apple extends first (above). */
   const uint32_t was_fp_math_ctrl = c->b.fp_math_ctrl;
   c->b.fp_math_ctrl = nir_fp_exact;
   if (x->bit_size < 32)
      x = pack ? nir_f2f32(&c->b, x) : nir_u2u32(&c->b, x);
   r = pack_by_nir(&c->b, x, alone ? name : fields, pack);
   for (unsigned i = 0; i < ARRAY_SIZE(pack_fields) && !r && !alone; i++)
      if (!strcmp(fields, pack_fields[i].name) && (!pack || x->num_components == pack_fields[i].count))
         r = pack_by_fields(&c->b, x, &pack_fields[i], is_signed, pack);
   if (r) {
      const unsigned bits = air_nir_bit_size(c, in->base.type);
      r = pack ? nir_u2uN(&c->b, r, bits) : nir_f2fN(&c->b, r, bits);
   }
   c->b.fp_math_ctrl = was_fp_math_ctrl;
   if (!r)
      return air_error(c, "intrinsic: air.%s.%s.%s, a pixel of a kind that is not known", n->part[0], name, fields);
   air_set(c, &in->base, air_val_ssa(c, r));
   return true;
}
