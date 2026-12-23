/* SPDX-License-Identifier: MIT-0 */
/* What the fields of a vertex's and a fragment's own instructions say: PVR_VARYING, PVR_RESULT, PVR_PIXEL, PVR_PIXEL_LOAD
 * and PVR_FLOW_ORDER of pvr_isa.h, which includes this. */
#ifndef PVR_ISA_GRAPHICS_H
#define PVR_ISA_GRAPHICS_H

/* PVR_OFF of PVR_FLOW_ORDER */
enum pvr_order {
	PVR_ORDER_PIXEL = 1,            /* the pixel's colours */
	PVR_ORDER_RESULT = 2,           /* whether they are there, how deep they are, what they stored */
};

/*
 * The coefficients of an input, a register each: with x and y counted in pixels from where the tile starts it is
 * x * PLANE_X + y * PLANE_Y + PLANE_AT there. PVR_CONVERT gets one of them, PVR_X10 saying which. An input that is the
 * same for the whole triangle is PLANE_AT; the triangle's number is in PLANE_X.
 */
enum pvr_plane { PVR_PLANE_X = 0, PVR_PLANE_Y = 1, PVR_PLANE_AT = 2 };

enum pvr_perspective {
	PVR_PERSPECTIVE_NONE = 0,
	PVR_PERSPECTIVE_ONE = 1,        /* over PVR_W's */
	PVR_PERSPECTIVE_KEEP = 2,       /* ... which is kept */
	PVR_PERSPECTIVE_KEPT = 3,       /* over the one that was kept */
};

/* where in its pixel an input is worked out */
enum pvr_place { PVR_PLACE_MIDDLE = 0, PVR_PLACE_SAMPLE = 1, PVR_PLACE_CENTROID = 2 };

/*
 * PVR_OP of PVR_RESULT. A vertex's are words, PVR_TO saying which: position x, y, z and w, what its shader gives to
 * fragments, the point's size, the viewport, the layer, the clip distances. A fragment has one, the bits of the second
 * kind: it is there if its condition is set, or with PVR_ASKS_NOT if it is clear.
 */
enum pvr_result_op {
	PVR_RESULT_WORD = 14,
	PVR_RESULT_LAST_WORD = 20,
	PVR_RESULT_FRAGMENT = 4,
	PVR_RESULT_SAMPLES = 1,         /* PVR_TO: only these */
	PVR_RESULT_DEPTH = 2,           /* PVR_SRC: this deep */
};

/*
 * How a pixel's storage has a colour; PVR_OFF is how many words into it. PVR_PARTS less one is how many of these there
 * are. The registers have halves, two in each, for both; of a whole word a half is just a half.
 */
enum pvr_pixel_format { PVR_PIXEL_UNORM8 = 0, PVR_PIXEL_HALVES = 2 };

enum pvr_blend_op { PVR_BLEND_ADD = 0, PVR_BLEND_SUBTRACT = 1, PVR_BLEND_FROM = 2, PVR_BLEND_LEAST = 3, PVR_BLEND_MOST = 4 };

/* what a colour is multiplied with. NOT: with what that is short of 1 */
enum pvr_blend {
	PVR_BLEND_ZERO = 0,
	PVR_BLEND_ONE = 1,
	PVR_BLEND_SRC = 2,
	PVR_BLEND_NOT_SRC = 3,
	PVR_BLEND_SRC_ALPHA = 4,
	PVR_BLEND_NOT_SRC_ALPHA = 5,
	PVR_BLEND_SRC_ALPHA_SATURATED = 6,
	PVR_BLEND_DST = 7,
	PVR_BLEND_NOT_DST = 8,
	PVR_BLEND_DST_ALPHA = 9,
	PVR_BLEND_NOT_DST_ALPHA = 10,
	PVR_BLEND_CONST = 11,
	PVR_BLEND_NOT_CONST = 12,
	PVR_BLEND_CONST_ALPHA = 13,
	PVR_BLEND_NOT_CONST_ALPHA = 14,
};

/* ... and an alpha */
enum pvr_blend_alpha {
	PVR_ALPHA_ZERO = 0,
	PVR_ALPHA_ONE = 1,
	PVR_ALPHA_SRC_ALPHA = 2,
	PVR_ALPHA_NOT_SRC_ALPHA = 3,
	PVR_ALPHA_DST_ALPHA = 5,
	PVR_ALPHA_NOT_DST_ALPHA = 6,
	PVR_ALPHA_CONST_ALPHA = 7,
	PVR_ALPHA_NOT_CONST_ALPHA = 8,
};

#endif /* PVR_ISA_GRAPHICS_H */
