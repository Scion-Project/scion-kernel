/* SPDX-License-Identifier: MIT-0 */
/* What the parts of the compiler's test share. */
#ifndef PVR_NIR_TEST_H
#define PVR_NIR_TEST_H

#include "pvr_nir_run.h"

#include "nir_builder.h"

extern unsigned test_checks, test_wrong;

uint32_t test_random(void);
/* a number of `bits` bits that is often one of the interesting ones */
uint64_t test_number(unsigned bits);
void test_check(bool good, const char *what, uint64_t got, uint64_t want);

/* a compute shader with groups of x * y * z */
nir_builder test_shader(const char *name, unsigned x, unsigned y, unsigned z);
/* compiles b's shader and runs it for the groups of `run`; the shader is gone afterwards */
bool test_run(nir_builder *b, struct run *run);
/* the program's words are done with; what it said of itself is not */
void test_words_done(struct run *run);
nir_def *test_load(nir_builder *b, unsigned words, unsigned bits, unsigned buffer, nir_def *offset);
void test_store(nir_builder *b, nir_def *value, unsigned buffer, nir_def *offset);

void test_operations(void);     /* pvr_nir_test_ops.c: every operation against NIR's own idea of it */
void test_halves(void);         /* pvr_nir_test_half.c: calculating in 16 bits */
void test_numbers(void);        /* pvr_nir_test_numbers.c: numbers that do not fit, and powers of those below 0 */
void test_programs(unsigned n); /* pvr_nir_test_programs.c: random ones, with branches and loops, against an interpreter */
void test_memory(void);         /* pvr_nir_test_memory.c: widths, atomics, groups and barriers */
void test_meetings(void);       /* pvr_nir_test_meet.c: groups that meet where not all of them are */
void test_simd(void);           /* pvr_nir_test_simd.c: what the instances of a SIMD-group do together */
void test_textures(void);       /* pvr_nir_test_textures.c: images looked at */
void test_images(void);         /* pvr_nir_test_images.c: images written, and both at once */
void test_vertex(void);         /* pvr_nir_test_vertex.c: attributes and results */
void test_fragment(void);       /* pvr_nir_test_fragment.c: what a triangle gives them, slopes, those given up */
void test_colors(void);         /* pvr_nir_test_colors.c: every kind of target, written, read and blended */
void test_samples(void);        /* pvr_nir_test_samples.c: pixels with several samples */
void test_starts(void);         /* pvr_nir_test_starts.c: the first colours of a tile, and how the core gets the last ones out */
void test_kernel(const char *file);     /* pvr_nir_test_air.c: a Metal function as Apple's compiler writes them */
/* pvr_nir_test_air_draw.c: those for vertices and fragments. False: that is none it knows */
bool test_air_draw(const char *file, nir_builder *b);
/* pvr_nir_test_more.c: those tests/air/make.py writes. False: that is none of them */
bool test_more(const char *file, nir_builder *b);
/* pvr_nir_test_sets.c: the same of tests/air/sets.py */
bool test_sets(const char *file, nir_builder *b);
/* pvr_nir_test_calls.c: that of tests/air/calls.py */
bool test_calls(const char *file, nir_builder *b);
/* pvr_nir_test_sides.c: that of tests/air/sides.py */
bool test_sides(const char *file, nir_builder *b);

#endif /* PVR_NIR_TEST_H */
