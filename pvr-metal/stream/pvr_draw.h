/* SPDX-License-Identifier: MIT-0 */
/*
 * Draws, made into the list the core reads (hakios.pvr_vdm.h). An encoder keeps what was set in struct pvr_encoder; each draw
 * writes only what is another than for the draw before it.
 */
#ifndef PVR_DRAW_H
#define PVR_DRAW_H

#include "hakios.pvr_ppp.h"
#include "hakios.pvr_vdm.h"
#include "pvr_bindings.h"
#include "pvr_pipeline.h"

#define PVR_CHANGED_VERTEX      1u      /* what the vertex shader is given */
#define PVR_CHANGED_FRAGMENT    2u
#define PVR_CHANGED_PLACE       4u      /* viewport and scissor */
#define PVR_CHANGED_BIAS        8u
#define PVR_CHANGED_STATE       0x10u   /* everything else */
#define PVR_CHANGED_ALL         0x1fu

struct pvr_encoder {
	uint32_t changed;               /* PVR_CHANGED_: the caller sets them, a draw that is made clears them */
	const struct pvr_pipeline *pipeline;
	struct pvr_viewport viewport;
	struct pvr_rectangle scissor;   /* may reach out of the picture */
	enum pvr_cull cull;
	bool front_is_ccw;
	bool clamps_depth;              /* the fragment shader has to have been compiled to do it */
	enum pvr_compare depth;         /* PVR_ALWAYS and false without a depth image */
	bool keeps_depth;
	bool stencil;
	struct pvr_stencil front, back;
	bool bias;
	float bias_constant, bias_slope, bias_clamp;
	struct pvr_bindings vertex, fragment;
};

struct pvr_draw {
	enum pvr_primitive primitive;
	struct pvr_numbers numbers;
	bool indexed;
	struct pvr_indices indices;     /* `bytes`: from there to the end of the buffer */
	int32_t base;                   /* added to every index */
	uint64_t arguments;             /* not 0: `numbers` and `base` are there, as Metal has them. Written by a compute job: this
	                                 * one's vertices have to wait for it (struct pvr_user_job). A draw's own pass cannot write them */
};

#define PVR_PIECES_MOST         1024u

/* a list while it grows. It is in pieces of up to 256 pairs; the core is given a table of them */
struct pvr_list {
	struct pvr_rooms *rooms;
	uint32_t width, height;
	uint8_t samples_log2;
	uint32_t *at, *piece;           /* where the next pair goes, and the start of the piece that is in */
	uint32_t table[PVR_VDM_ENTRY_WORDS * PVR_PIECES_MOST];
	uint32_t pieces;
	uint32_t vertex_shared;         /* registers: the most any vertex shader had */
	uint32_t vertex_scratch, fragment_scratch;      /* ... and what the hungriest of each needed (pvr_scratch()) */
	bool fragment_atomics;          /* one of the fragment shaders changes memory with atomics */
	uint64_t link[PVR_LINKS];       /* pvr_vdm_link()'s words, once they are there */

	/* what the last draw said: it holds until it is said again */
	uint32_t draws;
	const struct pvr_pipeline *pipeline;
	enum pvr_shape shape;
	struct pvr_kept {
		uint32_t n, data;               /* registers, and the program data that loads them */
		uint32_t word[PVR_SHAREDS_MOST];
	} vertex, fragment;
};

void pvr_list_begin(struct pvr_list *list, struct pvr_rooms *rooms, uint32_t width, uint32_t height, uint8_t samples_log2);
enum pvr_result pvr_list_draw(struct pvr_list *list, struct pvr_encoder *e, const struct pvr_draw *draw, struct pvr_say *say);
/* the end, the table and the root that a job names */
enum pvr_result pvr_list_end(struct pvr_list *list, uint64_t *root, struct pvr_say *say);

#endif /* PVR_DRAW_H */
