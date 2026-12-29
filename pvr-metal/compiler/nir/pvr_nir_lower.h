/* SPDX-License-Identifier: MIT-0 */
/* NIR made simple enough for pvr_nir_*.c: one number at a time, 32 bits each, no SSA between blocks. */
#ifndef PVR_NIR_LOWER_H
#define PVR_NIR_LOWER_H

#include "nir.h"

/* what is wrong with it, or NULL */
const char *pvr_nir_lower(nir_shader *nir);

/* SIMD-groups (pvr_nir_subgroup.c); load_subgroup_invocation is an instance's number in its task behind it */
bool pvr_nir_lower_simd(nir_shader *nir);

/* loads and stores that promise an evener address than they have (pvr_nir_align.c) */
bool pvr_nir_lower_align(nir_shader *nir);

/* numbers that do not fit, and powers of what is below 0 (pvr_nir_numbers.c). Before anything makes these simpler */
bool pvr_nir_lower_numbers(nir_shader *nir);

/* where a group meets, all of it come (pvr_nir_meet.c). What is wrong, or NULL */
const char *pvr_nir_lower_meetings(nir_shader *nir);

/*
 * Textures and images (pvr_nir_lower_texture.c). Behind it an image_size of four components is PVR_SHARED_TEXTURE_SIZE, an
 * image_format whether an image is sRGB, and a texture instruction may have these flags in backend_flags.
 */
#define PVR_TEXTURE_SHARED      1u      /* looks at an image the shader writes */
#define PVR_TEXTURE_SIDES       2u      /* wants a texel of a cube: an array of its sides (PVR_IMAGE_SIDES) */
void pvr_nir_lower_textures(nir_shader *nir);

/* textures that are chosen when the shader runs (pvr_nir_lower_chosen.c): how many there can be of them and of samplers */
#define PVR_TEXTURES_MOST       256u
#define PVR_SAMPLERS_MOST       16u

/* something about texture or sampler `index`, a number or a vector */
typedef nir_def *pvr_chosen_say(struct nir_builder *b, unsigned index);

nir_def *pvr_chosen_word(struct nir_builder *b, nir_def *which, unsigned all, pvr_chosen_say *word);
/* its number, chosen or not */
nir_def *pvr_texture_which(struct nir_builder *b, nir_tex_instr *tex);
bool pvr_texture_is_chosen(nir_tex_instr *tex);
/* gives it the handles; `b` is before it, and behind it afterwards */
void pvr_texture_turns(struct nir_builder *b, nir_tex_instr *tex);

/* no simplification takes a half for the float it was made from (pvr_nir_half.c) */
bool pvr_nir_keep_halves(nir_shader *nir);
/* conversions between halves or bytes and the other kind of number, through words (pvr_nir_lower_convert.c) */
bool pvr_nir_lower_convert(nir_shader *nir);

/* arrays of a shader's own (pvr_nir_scratch.c): into registers or scratch, then to where its words are */
void pvr_nir_lower_arrays(nir_shader *nir);
void pvr_nir_lower_scratch(nir_shader *nir);

#endif /* PVR_NIR_LOWER_H */
