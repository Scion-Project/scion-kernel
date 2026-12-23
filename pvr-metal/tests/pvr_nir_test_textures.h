/* SPDX-License-Identifier: MIT-0 */
/* Images and texture instructions, put together for the tests of both. */
#ifndef PVR_NIR_TEST_TEXTURES_H
#define PVR_NIR_TEST_TEXTURES_H

#include "pvr_nir_test.h"

#include "pvr_layout.h"

/* every format there is, and what Mesa calls it */
struct test_format {
	enum pvr_pixel pixel;
	enum pipe_format format;
};
extern const struct test_format test_formats[];
extern const unsigned test_formats_n;

/* image `n` of a run: 32 texels wide, 16 high and 8 deep, as far as it has those sides; a cube's have 8. An array has 3 layers */
void test_image(struct run *r, unsigned n, enum glsl_sampler_dim dim, bool array, enum pvr_pixel pixel, uint32_t levels);
/* where a texel of it is */
uint8_t *test_texel(struct run *r, unsigned n, uint32_t level, uint32_t x, uint32_t y, uint32_t z, uint32_t layer);
/* where a sample is, of one that has several: as the simulated core has them */
uint8_t *test_sample(struct run *r, unsigned n, uint32_t x, uint32_t y, uint32_t sample);
struct pvr_sampler test_sampler(bool linear);

/* an instruction with room for `sources`, each put in the next free place, and then the whole of it */
nir_tex_instr *test_tex(nir_builder *b, nir_texop op, enum glsl_sampler_dim dim, bool array, nir_alu_type type, unsigned sources);
void test_tex_src(nir_tex_instr *tex, nir_tex_src_type type, nir_def *def);
nir_def *test_tex_put(nir_builder *b, nir_tex_instr *tex);

#endif /* PVR_NIR_TEST_TEXTURES_H */
