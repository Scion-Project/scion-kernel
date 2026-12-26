/* SPDX-License-Identifier: MIT-0 */
/* What this project's driver makes of the cases in a file (compare_case.h), on the software core, against what is in there. */
#ifndef COMPARE_H
#define COMPARE_H

#include "compare_case.h"

/* -- played -- */

struct compare_kept {
	uint32_t kind, stage, index;
	struct NmbTexture *texture;             /* or */
	struct NmbBuffer *buffer;
};

struct compare_play {
	const struct compare_case *is;
	struct NmbDevice *device;
	struct NmbFunction *function[COMPARE_STAGES];
	struct compare_kept kept[128];          /* textures and buffers there are */
	unsigned n_kept;
};

/* false: the driver refused, which mm_last_error() has. What is wrong with the file ends the process */
bool compare_play(struct compare_play *play, struct NmbDevice *device, const struct compare_case *is);
/* the bytes now of what `after` is about, as it has them. free() them */
uint8_t *compare_play_read(const struct compare_play *play, const struct compare_piece *after);

/* -- looked at -- */

struct compare_seen {
	uint32_t parts, wrong;                  /* texels, or words of four bytes; those too far from Apple's */
	uint32_t open;                          /* texels that are something else where Apple's have a part that is no number */
	float worst;                            /* 1: as much as is allowed */
	uint32_t at, stage;                     /* the worst one, and what it is in */
	bool target;
	char is[40], should[40];
};

/* how many of the wrong ones to print, of each piece */
extern unsigned compare_lines;

void compare_texels(const struct NmbTextureDescriptor *texture, const uint8_t *is, const uint8_t *should, struct compare_seen *seen);
/* nobody knows here what a buffer has in it: a word is right when it is under one of the ways to read it */
void compare_words(const uint8_t *is, const uint8_t *should, uint32_t bytes, struct compare_seen *seen);
/* a target, for people: PATH, a picture (PPM) of what there is on the left and what there should be on the right */
bool compare_show(const char *path, const struct NmbTextureDescriptor *texture, const uint8_t *is, const uint8_t *should);

#endif /* COMPARE_H */
