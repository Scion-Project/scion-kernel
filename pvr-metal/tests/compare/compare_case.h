/* SPDX-License-Identifier: MIT-0 */
/*
 * One draw or one dispatch with all it reads, and what a GPU made of it: a file that reference.m writes with Apple's Metal on
 * a Mac, and that compare.c plays with this project's driver. A row of pieces, each a head and its bytes. Both programs run on
 * the same machine: structures are in the file as they are in memory.
 *
 * Such a file can hold the name of a library, and numbers; never a shader. It is made and used on the test machine only.
 */
#ifndef COMPARE_CASE_H
#define COMPARE_CASE_H

#include "NativeMetalObjects.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

enum compare_kind {
	COMPARE_LIBRARY = 1,            /* a metallib's path, or one of a module of AIR: a stage's own, or for all at 0 */
	COMPARE_FUNCTION,               /* its name in there */
	COMPARE_CONSTANT,               /* struct compare_constant */
	COMPARE_PIPELINE,               /* struct NmbRenderPipelineDescriptor without its functions */
	COMPARE_DRAW,                   /* struct compare_draw */
	COMPARE_GROUPS,                 /* struct compare_groups: a dispatch */
	COMPARE_GROUP_MEMORY,           /* uint32_t: bytes at that index */
	COMPARE_BUFFER,
	COMPARE_TEXTURE,                /* struct NmbTextureDescriptor, then the texels: a layer after the other, each with its levels */
	COMPARE_SAMPLER,                /* struct NmbSamplerDescriptor */
	COMPARE_TARGET,                 /* as COMPARE_TEXTURE */
	COMPARE_AFTER = 0x100,          /* with one of the kinds above: what was in it when the GPU was through */
};

enum compare_stage { COMPARE_COMPUTE, COMPARE_VERTEX, COMPARE_FRAGMENT, COMPARE_STAGES };    /* as Metal's calls have them */

#define COMPARE_DEPTH   8u      /* the index of the target that is the depth, behind the colours */

struct compare_piece {
	uint32_t kind, stage, index, bytes;
};

struct compare_constant {
	uint64_t type, index;
	uint32_t length;
	bool named;
	char name[96];
	uint8_t bytes[64];
};

struct compare_draw {
	uint32_t primitive, start, count, instances;
	float blend[4];
};

struct compare_groups {
	uint64_t threads[3], group[3];
};

/* how a texture's texels are in the file: bytes of one, or of one block of `block` x `block`. 0: a format that is not here */
uint32_t compare_texel(uint64_t format);
/* a level's sides */
void compare_level(const struct NmbTextureDescriptor *texture, uint32_t level, uint64_t size[3]);
/* layers there are, a cube's sides too */
uint32_t compare_layers(const struct NmbTextureDescriptor *texture);
/* where a level of a layer starts, from the texels' start. The layer behind the last one: how many bytes there are */
uint64_t compare_place(const struct NmbTextureDescriptor *texture, uint32_t layer, uint32_t level);

/* writing: a piece, its bytes in up to two parts */
void compare_put(FILE *f, uint32_t kind, uint32_t stage, uint32_t index, const void *bytes, uint32_t n, const void *more, uint32_t more_n);

/* reading */
struct compare_case {
	uint8_t *bytes;
	size_t n;
};
bool compare_open(struct compare_case *c, const char *path);
void compare_close(struct compare_case *c);
/* the piece behind `after`, or the first one after NULL; NULL: no more. Its bytes are behind it */
const struct compare_piece *compare_next(const struct compare_case *c, const struct compare_piece *after);
const struct compare_piece *compare_find(const struct compare_case *c, uint32_t kind, uint32_t stage, uint32_t index);

#endif /* COMPARE_CASE_H */
