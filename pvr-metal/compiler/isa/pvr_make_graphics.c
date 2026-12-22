/* SPDX-License-Identifier: MIT-0 */
#include "pvr_make_graphics.h"

/* the condition has no say in whether a colour or a fragment's result is sent: it is what the result says */
static struct pvr_instruction
pvr_make_sent(enum pvr_kind kind, enum pvr_when when)
{
	return (struct pvr_instruction){ .kind = kind, .field = { [PVR_WHEN] = when } };
}

static void
pvr_make_operand(struct pvr_instruction *in, enum pvr_field bank, struct pvr_register reg)
{
	in->field[bank] = reg.bank;
	in->field[bank + 1] = reg.index;
}

struct pvr_instruction
pvr_make_varying(uint32_t parts, struct pvr_register to, uint32_t first, enum pvr_perspective over, uint32_t w)
{
	struct pvr_instruction in = pvr_make_sent(PVR_VARYING, PVR_ALWAYS);

	pvr_make_operand(&in, PVR_DST_BANK, to);
	in.field[PVR_SRC] = first;
	in.field[PVR_ROWS] = parts;
	in.field[PVR_PERSPECTIVE] = over;
	in.field[PVR_W] = w;
	return in;
}

struct pvr_instruction
pvr_make_plane(struct pvr_register to, uint32_t coefficient, enum pvr_plane plane)
{
	struct pvr_instruction in = pvr_make_convert((enum pvr_conversion)0, 1, to, pvr_register(PVR_BANK_COEFFICIENT, coefficient));

	in.field[PVR_X10] = plane;
	return in;
}

struct pvr_instruction
pvr_make_place(struct pvr_register to)
{
	struct pvr_instruction in = pvr_make_integer(PVR_INTEGER_SELECT, PVR_TYPE_U32, to, pvr_register(PVR_BANK_SPECIAL, PVR_SPECIAL_X),
	    pvr_register(PVR_BANK_SPECIAL, PVR_SPECIAL_Y), PVR_ZERO);

	pvr_make_operand(&in, PVR_CHAIN_BANK, pvr_register(PVR_BANK_NEXT, 0));
	in.field[PVR_S1_TYPE] = PVR_TYPE_U32;
	in.field[PVR_CMP] = PVR_COMPARE_PAIR;
	in.field[PVR_CMP_ON] = 2;
	in.field[PVR_IF_TRUE] = 1;
	return in;
}

struct pvr_instruction
pvr_make_slope(enum pvr_float_op way, struct pvr_register to, struct pvr_register of)
{
	return pvr_make_float(way, to, of, PVR_ZERO, PVR_ZERO);
}

struct pvr_instruction
pvr_make_word(uint32_t at, struct pvr_register from, bool last)
{
	struct pvr_instruction in = pvr_make_sent(PVR_RESULT, PVR_ALWAYS);

	in.field[PVR_OP] = last ? PVR_RESULT_LAST_WORD : PVR_RESULT_WORD;
	pvr_make_operand(&in, PVR_TO_BANK, pvr_register(PVR_BANK_NUMBER, at));
	pvr_make_operand(&in, PVR_SRC_BANK, from);
	return in;
}

struct pvr_instruction
pvr_make_fragment(bool set, struct pvr_register depth, struct pvr_register samples)
{
	struct pvr_instruction in = pvr_make_sent(PVR_RESULT, (enum pvr_when)0);

	in.field[PVR_OP] = PVR_RESULT_FRAGMENT | (depth.bank != PVR_BANK_NONE ? PVR_RESULT_DEPTH : 0) |
	    (samples.bank != PVR_BANK_NONE ? PVR_RESULT_SAMPLES : 0);
	in.field[PVR_ASKS_NOT] = !set;
	pvr_make_operand(&in, PVR_TO_BANK, samples);
	pvr_make_operand(&in, PVR_SRC_BANK, depth);
	return in;
}

struct pvr_instruction
pvr_make_order(enum pvr_order what)
{
	struct pvr_instruction in = pvr_make_flow(PVR_FLOW_ORDER);

	in.field[PVR_OFF] = what;
	return in;
}

struct pvr_instruction
pvr_make_pixel(enum pvr_pixel_format format, uint32_t parts, uint32_t at, struct pvr_register from, bool wide)
{
	struct pvr_instruction in = pvr_make_sent(PVR_PIXEL, (enum pvr_when)0);

	in.field[PVR_OVER] = 1;
	pvr_make_operand(&in, PVR_SRC_BANK, from);
	in.field[PVR_OFF] = at;
	in.field[PVR_PIXEL_FMT] = format;
	in.field[PVR_PARTS] = parts - 1u;
	in.field[PVR_WIDE] = wide;
	return in;
}

struct pvr_instruction
pvr_make_blended(struct pvr_instruction pixel, const struct pvr_blended *how, struct pvr_register constant)
{
	pixel.field[PVR_OVER] = 0;
	pixel.field[PVR_WIDE] = 1;
	pvr_make_operand(&pixel, PVR_CONST_BANK, constant);
	pixel.field[PVR_COLOR_OP] = how->color;
	pixel.field[PVR_ALPHA_OP] = how->alpha;
	pixel.field[PVR_COLOR_SRC] = how->color_src;
	pixel.field[PVR_COLOR_DST] = how->color_dst;
	pixel.field[PVR_ALPHA_SRC] = how->alpha_src;
	pixel.field[PVR_ALPHA_DST] = how->alpha_dst;
	pixel.field[PVR_SRGB] = how->srgb;
	return pixel;
}

struct pvr_instruction
pvr_make_pixel_load(struct pvr_register to, enum pvr_pixel_format format, uint32_t at)
{
	struct pvr_instruction in = pvr_make_sent(PVR_PIXEL_LOAD, PVR_ALWAYS);

	pvr_make_operand(&in, PVR_DST_BANK, to);
	in.field[PVR_OFF] = at;
	in.field[PVR_PIXEL_FMT] = format != PVR_PIXEL_UNORM8;
	return in;
}
