/* SPDX-License-Identifier: MIT-0 */
/*
 * What only vertex and fragment shaders have, made simple enough for pvr_select_*.c. Each of these is false when a
 * shader wants something there is no way to do; `wrong` says what.
 *
 * Behind them, in both: an input's base is its first coefficient, load_output and store_output are done where they are,
 * one after the other, and all outputs are stored in the last block, the last one last.
 */
#ifndef PVR_STAGE_H
#define PVR_STAGE_H

#include "pvr_graphics.h"

#include "nir.h"
#include "nir_builder.h"

/* attributes loaded from their buffers; outputs a word each, the base saying which */
bool pvr_vertex_lower(nir_shader *nir, const struct pvr_vertex_state *state, struct pvr_vertex_program *program, const char **wrong);

/*
 * Inputs counted; then, at the end and in this order: how deep it is, which samples it has, whether it is there
 * (PVR_STAGE_THERE), and the colours in words as the pixel's storage has them, the base saying where. load_output gives two
 * such words.
 */
#define PVR_STAGE_THERE         FRAG_RESULT_STENCIL       /* no shader gets here with that one */
bool pvr_fragment_lower(nir_shader *nir, const struct pvr_fragment_state *state, struct pvr_fragment_program *program, const char **wrong);

/* -- of both (pvr_stage.c) -- */

/* variables of inputs and outputs made loads and stores, the stores at the end */
void pvr_stage_begin(nir_shader *nir);
bool pvr_stage_stop(const char **wrong, const char *why);
/* 32 bits wide, whatever an input or output has */
nir_def *pvr_stage_wide(nir_builder *b, nir_def *def, nir_alu_type type);
/* the last block, where the outputs are stored */
nir_block *pvr_stage_last(nir_shader *nir);

/* -- of fragments -- */

/* those that are there no longer go on without a trace; whether one is, for the end (pvr_fragment_kill.c) */
void pvr_fragment_kill(nir_shader *nir, struct pvr_fragment_program *program, nir_variable **gone);
/* coefficients given to everything that comes from the triangle (pvr_fragment_inputs.c) */
bool pvr_fragment_inputs(nir_shader *nir, const struct pvr_fragment_state *state, struct pvr_fragment_program *program, const char **wrong);
/* colours blended where the core cannot, and turned into what is stored (pvr_fragment_colors.c) */
bool pvr_fragment_colors(nir_shader *nir, const struct pvr_fragment_state *state, struct pvr_fragment_program *program, const char **wrong);

#endif /* PVR_STAGE_H */
