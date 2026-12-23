/* SPDX-License-Identifier: MIT-0 */
/* Whole instructions, as pvr_make.h has them, for what only vertices and fragments do. */
#ifndef PVR_MAKE_GRAPHICS_H
#define PVR_MAKE_GRAPHICS_H

#include "pvr_make.h"

/* `parts` inputs, 1 to 4, from coefficient `first` on: floats in the middle of the pixel. `over`: PVR_PERSPECTIVE_NONE or
 * _ONE, 1 / w being coefficient `w`, 0 to 15 */
struct pvr_instruction pvr_make_varying(uint32_t parts, struct pvr_register to, uint32_t first, enum pvr_perspective over, uint32_t w);
/* one number out of a coefficient, as the triangle has it: enum pvr_plane */
struct pvr_instruction pvr_make_plane(struct pvr_register to, uint32_t coefficient, enum pvr_plane plane);
/* where the middle of the pixel is: x and y, two registers */
struct pvr_instruction pvr_make_place(struct pvr_register to);
/* PVR_FLOAT_DDX or PVR_FLOAT_DDY */
struct pvr_instruction pvr_make_slope(enum pvr_float_op way, struct pvr_register to, struct pvr_register of);

/* a vertex's result `at`; the last one says so */
struct pvr_instruction pvr_make_word(uint32_t at, struct pvr_register from, bool last);
/* a fragment's: it is there if its condition is `set`, so deep and with these samples unless they are PVR_NOWHERE */
struct pvr_instruction pvr_make_fragment(bool set, struct pvr_register depth, struct pvr_register samples);

/* the last instruction of its block (compiler/ir) */
struct pvr_instruction pvr_make_order(enum pvr_order what);

/* `parts` components of a colour, 1 to 4, `at` words into the pixel's storage, in the place of what is there. From one
 * register, or with `wide` from two */
struct pvr_instruction pvr_make_pixel(enum pvr_pixel_format format, uint32_t parts, uint32_t at, struct pvr_register from, bool wide);

/* ... or blended with it: always from two registers, four halves */
struct pvr_blended {
	enum pvr_blend_op color, alpha;
	enum pvr_blend color_src, color_dst;
	enum pvr_blend_alpha alpha_src, alpha_dst;
	bool srgb;
};
/* `constant`: two shared registers, or PVR_NOWHERE */
struct pvr_instruction pvr_make_blended(struct pvr_instruction pixel, const struct pvr_blended *how, struct pvr_register constant);

/* two registers of what is there: four halves out of bytes, or the two words themselves */
struct pvr_instruction pvr_make_pixel_load(struct pvr_register to, enum pvr_pixel_format format, uint32_t at);

#endif /* PVR_MAKE_GRAPHICS_H */
