/* SPDX-License-Identifier: MIT-0 */
/*
 * Whole instructions for a PowerVR 71.x core, by what they do: the fields nobody asked about are what the core wants
 * there. No waits are in them; PVR_ISSUE, PVR_WAIT_FINE, PVR_WAIT_SYNC and PVR_WHEN are the caller's.
 */
#ifndef PVR_MAKE_H
#define PVR_MAKE_H

#include "pvr_isa.h"

struct pvr_register {
	enum pvr_bank bank;
	uint32_t index;
};

/* the number 0, for operands and for `nothing` as a result use PVR_NOWHERE */
#define PVR_ZERO        ((struct pvr_register){ PVR_BANK_CONSTANT, 0 })
#define PVR_NOWHERE     ((struct pvr_register){ PVR_BANK_NONE, 0 })

static inline struct pvr_register
pvr_register(enum pvr_bank bank, uint32_t index)
{
	return (struct pvr_register){ bank, index };
}

/* operands an operation has no use for are PVR_ZERO: see enum pvr_float_op and enum pvr_integer_op */
struct pvr_instruction pvr_make_float(enum pvr_float_op op, struct pvr_register to, struct pvr_register s0,
    struct pvr_register s1, struct pvr_register s2);
struct pvr_instruction pvr_make_move(struct pvr_register to, struct pvr_register from);
struct pvr_instruction pvr_make_float_least(struct pvr_register to, struct pvr_register a, struct pvr_register b);
struct pvr_instruction pvr_make_float_most(struct pvr_register to, struct pvr_register a, struct pvr_register b);
/* the condition becomes `a how b`; the next float instruction may choose by it: `if_set` or `if_clear` */
struct pvr_instruction pvr_make_float_compare(enum pvr_float_compare how, struct pvr_register a, struct pvr_register b);
struct pvr_instruction pvr_make_choice(struct pvr_register to, struct pvr_register if_set, struct pvr_register if_clear);

/* PVR_TYPE_U32 or PVR_TYPE_S32 */
struct pvr_instruction pvr_make_integer(enum pvr_integer_op op, enum pvr_type type, struct pvr_register to,
    struct pvr_register s0, struct pvr_register s1, struct pvr_register s2);
/* the upper word of a product */
struct pvr_instruction pvr_make_product_top(enum pvr_type type, struct pvr_register to, struct pvr_register a, struct pvr_register b);
/* a 64-bit sum of a wide number and a 32-bit one: `top` is not a temporary or a shared register */
struct pvr_instruction pvr_make_wide_sum(struct pvr_register to, struct pvr_register top, struct pvr_register low,
    struct pvr_register high, enum pvr_type type, struct pvr_register more);
/* the condition becomes `a how b` */
struct pvr_instruction pvr_make_integer_compare(enum pvr_compare how, enum pvr_type type, struct pvr_register a, struct pvr_register b);
/* `a how b` ? if_true : if_false, without the condition. b: a local, a chain or PVR_ZERO */
struct pvr_instruction pvr_make_integer_choice(enum pvr_compare how, enum pvr_type type, struct pvr_register to,
    struct pvr_register a, struct pvr_register b, struct pvr_register if_true, struct pvr_register if_false);

/* PVR_LUT as if the operands were these */
enum pvr_logic { PVR_LOGIC_A = 0xaaaa, PVR_LOGIC_B = 0xcccc, PVR_LOGIC_C = 0xf0f0 };

struct pvr_instruction pvr_make_logic(uint32_t lut, struct pvr_register to, struct pvr_register a, struct pvr_register b,
    struct pvr_register c);
struct pvr_instruction pvr_make_shift_left(struct pvr_register to, struct pvr_register what, struct pvr_register by);
struct pvr_instruction pvr_make_shift_right(enum pvr_shift how, struct pvr_register to, struct pvr_register what, struct pvr_register by);
struct pvr_instruction pvr_make_reverse(struct pvr_register to, struct pvr_register what);
/* `width` bits from bit `place` on, 0 to 31 of them */
struct pvr_instruction pvr_make_extract(bool with_sign, struct pvr_register to, struct pvr_register what, struct pvr_register place,
    struct pvr_register width);
/* a mask of `width` bits, 0 to 31, from bit 0 on */
struct pvr_instruction pvr_make_mask(struct pvr_register to, struct pvr_register width);
/* `to` is a chain or a local. From the other end: the first bit from below is asked for with PVR_COUNT_ABOVE */
struct pvr_instruction pvr_make_count(enum pvr_count how, bool other_end, struct pvr_register to, struct pvr_register what);

struct pvr_instruction pvr_make_convert(enum pvr_conversion how, uint32_t n, struct pvr_register to, struct pvr_register from);
struct pvr_instruction pvr_make_math(enum pvr_math_fn fn, struct pvr_register to, struct pvr_register from);

/* `words` registers; the address is in two registers, `offset` one more or PVR_NOWHERE */
struct pvr_instruction pvr_make_load(uint32_t words, struct pvr_register to, struct pvr_register address, struct pvr_register offset);
struct pvr_instruction pvr_make_store(uint32_t words, struct pvr_register from, struct pvr_register address, struct pvr_register offset);
/* one of those whose words are `apart` bytes from each other, the first `skip` of them left out */
#define PVR_APART_MOST  1023u
#define PVR_SKIP_MOST   3u
struct pvr_instruction pvr_make_apart(struct pvr_instruction access, uint32_t apart, uint32_t skip);
struct pvr_instruction pvr_make_atomic(enum pvr_atomic_op op, struct pvr_register to, struct pvr_register from,
    struct pvr_register address, struct pvr_register offset);

/*
 * An image looked at: `source` is a row of registers with the coordinates, the layer, what is compared, the instance's own
 * level, the gradients (x by x, x by y, y by x ...) and the offsets, of those there are; the fields that say which and
 * PVR_PARTS are the caller's. Four numbers that were gathered come as (0, 0), (1, 0), (0, 1), (1, 1).
 */
struct pvr_instruction pvr_make_texture(enum pvr_texture_op op, struct pvr_register to, struct pvr_register source,
    struct pvr_register image, struct pvr_register sampler);
/* offsets in texels, -32 to 31, in one word */
#define PVR_OFFSET(axis, texels)        (((uint32_t)(texels) & 0x3fu) << (PVR_OFFSET_BITS * (axis)))
/* two registers for pvr_make_store_texel() and atomics. The condition is set where there is no such texel. `axes`: a bit
 * each for x, y, and the depth or layer; `at` is a row of those there are */
struct pvr_instruction pvr_make_texel(uint32_t axes, struct pvr_register to, struct pvr_register at, struct pvr_register image);
/* four numbers as a texel has them, in up to four registers. `how`: a shared register with an image's pack word (state/pvr_pixel.h) */
struct pvr_instruction pvr_make_pack(struct pvr_register to, struct pvr_register from, struct pvr_register how);
struct pvr_instruction pvr_make_store_texel(struct pvr_register packed, struct pvr_register texel);

/* what was stored before the group met is there for the loads behind it */
struct pvr_instruction pvr_make_fence(void);

/* the instances' levels by `n`: see enum pvr_mask_op */
struct pvr_instruction pvr_make_levels(enum pvr_mask_op op, uint32_t n);
/* ... only where the condition is set, or clear */
struct pvr_instruction pvr_make_levels_if(enum pvr_mask_op op, uint32_t n, bool set);
/* out of `level` - 1 ifs and loops, a loop counting twice */
struct pvr_instruction pvr_make_leave(uint32_t level);
#define PVR_LEVEL_MOST  15u
/* ... every one is 0: before the first of these */
struct pvr_instruction pvr_make_levels_none(void);

struct pvr_instruction pvr_make_flow(enum pvr_flow_op op);
/* `words`: from the first of this one, back when below 0 */
struct pvr_instruction pvr_make_branch(enum pvr_when_branch when, int32_t words);

#endif /* PVR_MAKE_H */
