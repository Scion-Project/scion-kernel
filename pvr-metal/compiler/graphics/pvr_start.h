/* SPDX-License-Identifier: MIT-0 */
/*
 * The shader that gives each pixel of a tile what is there before the first triangle: colours the driver was given, or
 * what the targets have in memory. The core starts it by itself, for every pixel (stream/pvr_picture.h).
 */
#ifndef PVR_START_H
#define PVR_START_H

#include "pvr_graphics.h"

/* the buffer with the colours: four words for each target, floats or whole numbers as its format has them */
#define PVR_START_COLORS        31u

enum pvr_begins {
	PVR_BEGINS_ANYHOW,              /* nobody asks what is there */
	PVR_BEGINS_COLOR,
	PVR_BEGINS_TEXTURE,             /* texture n is target n's image, the level and the layer that is drawn to alone */
};

struct pvr_start_state {
	struct {
		enum pipe_format format;        /* PIPE_FORMAT_NONE: there is none */
		uint8_t at;                     /* as in struct pvr_target */
		enum pvr_begins begins;
	} target[PVR_TARGETS_MOST];
	uint8_t samples_log2;           /* of every target and its image. More than one: the shader runs once for each */
};

/* false: program->wrong. Nothing to give is wrong as well: such a pass has no such shader */
bool pvr_start_compile(const struct pvr_start_state *state, struct pvr_program *program);

#endif /* PVR_START_H */
