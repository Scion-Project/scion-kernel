/* SPDX-License-Identifier: MIT-0 */
/*
 * Shaders in NIR, Mesa's form for them, made into programs for a PowerVR 71.x core. tools/mesa/air makes NIR of Apple's
 * shaders.
 */
#ifndef PVR_NIR_H
#define PVR_NIR_H

#include "pvr_graphics.h"
#include "pvr_ir.h"

typedef struct nir_shader nir_shader;
typedef struct nir_shader_compiler_options nir_shader_compiler_options;

/* What the core does itself; the rest is for NIR's own passes to take apart. A shader is made with these. */
extern const nir_shader_compiler_options pvr_nir_options;

/* `nir` is changed on the way and stays the caller's. False: program.wrong. The first is for compute shaders */
bool pvr_nir_compile(nir_shader *nir, struct pvr_program *program);
bool pvr_nir_compile_vertex(nir_shader *nir, const struct pvr_vertex_state *state, struct pvr_program *program);
bool pvr_nir_compile_fragment(nir_shader *nir, const struct pvr_fragment_state *state, struct pvr_program *program);

#endif /* PVR_NIR_H */
