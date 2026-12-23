/* SPDX-License-Identifier: MIT */
/* A Metal function's AIR as NIR, linked with the function on the other side of the rasteriser: what a back end's compiler
 * starts from, and the part of a compiled shader's key that says which function it is. */
#ifndef NM_AIR_TRANSLATE_H
#define NM_AIR_TRANSLATE_H

#include "mesa/air_function.h"

#include "util/mesa-blake3.h"

/* -- a shader's key -- */

/* The function: its name, its code and its constants' values */
void mm_air_hash(struct mesa_blake3 *, const struct mm_air_function *);
/* The visible functions it calls (MTLLinkedFunctions), by name and body: a call of one is its body, inlined */
void mm_air_hash_linked(struct mesa_blake3 *, const struct mm_air_function *const *linked, unsigned count);
/* What a vertex function's outputs are called and where they are: a fragment function finds its inputs by that */
void mm_air_hash_outputs(struct mesa_blake3 *, const struct mm_air_function *vertex);

/* -- its code -- */

/* NULL, with the error set: something the front end does not translate. The shader and *info are ctx's. */
nir_shader *mm_air_translate(void *ctx, const struct mm_air_function *, const struct mm_air_function *const *linked,
                             unsigned count, struct air_shader_info *info);
/* A vertex function's inputs numbered by Metal's attribute index */
void mm_air_number_attributes(nir_shader *);
/* A fragment function's inputs take the slots of the vertex function's outputs of the same name. False, with the error
 * set: it reads one the vertex function does not write. */
bool mm_air_link_inputs(nir_shader *, const struct mm_air_function *fragment, const struct air_shader_info *info,
                        const struct mm_air_function *vertex);

#endif /* NM_AIR_TRANSLATE_H */
