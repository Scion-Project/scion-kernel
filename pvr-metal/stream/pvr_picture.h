/* SPDX-License-Identifier: MIT-0 */
/*
 * A render pass: what is drawn to, what is there before the first draw and what is kept behind the last one, made into the
 * job the kernel takes (hakios.pvr_user.h).
 */
#ifndef PVR_PICTURE_H
#define PVR_PICTURE_H

#include "hakios.pvr_pass.h"
#include "hakios.pvr_user.h"
#include "pvr_draw.h"
#include "pvr_pixel_store.h"

enum pvr_start { PVR_START_WHATEVER, PVR_START_IMAGE, PVR_START_CLEAR };

/* memory of one level and layer of an image. address 0: there is none */
struct pvr_target_place {
	uint64_t address;
	uint32_t stride;                /* pixels a row, for images in rows; 0: in the core's order */
	uint32_t width, height;         /* the level's, when it is larger than the picture; 0: they are the same */
};

struct pvr_picture_target {
	enum pvr_pixel pixel;           /* PVR_PIXEL_NONE: there is none */
	enum pvr_start starts;
	bool stores;
	/* With as many samples as the picture. There has to be memory for it even if it is not stored: see ->again */
	struct pvr_target_place image;
	struct pvr_target_place resolved;       /* not 0: one sample a pixel, made of all of them */
};

struct pvr_picture_plane {
	bool here;
	enum pvr_start starts;
	bool stores;
};

/* the shader that gives each pixel its first colours: compiler/graphics/pvr_start.h makes it, once for a set of targets */
struct pvr_picture_start {
	const struct pvr_shader *shader;        /* NULL: nothing is cleared or loaded */
	const struct pvr_bindings *bindings;    /* its images and colours */
};

struct pvr_picture_state {
	uint32_t width, height;
	uint8_t samples_log2;
	struct pvr_picture_target target[PVR_STORES_MOST];
	struct pvr_picture_start start;
	/* When the triangles are more than there is memory to sort them in, the core colours those it has, stores every target
	 * and goes on; then this gives each pixel what it had. It loads all targets, also those that start cleared */
	struct pvr_picture_start again;
	enum pvr_depth_kind depth_kind;
	struct pvr_picture_plane depth, stencil;
	uint64_t depth_address, stencil_address;        /* memory again, whether stored or not */
	uint32_t depth_bytes;
	uint32_t depth_width, depth_height;             /* as struct pvr_target_place's */
	float clear_depth;
	uint8_t clear_stencil;
};

/* where each target is in a pixel's storage, one behind the other: the fragment shaders have to be compiled for the same
 * (struct pvr_target.at). How many words that is; more than PVR_PASS_PIXEL_WORDS, or 0 for a format: PVR_NO at the start */
uint32_t pvr_picture_words(const struct pvr_picture_state *state, uint8_t at[PVR_STORES_MOST]);

struct pvr_picture {
	struct pvr_list list;
	struct pvr_pass pass;
};

/* the pass's own programs are written; then pvr_list_draw() on ->list, and the end. The state need not stay */
enum pvr_result pvr_picture_begin(struct pvr_picture *picture, const struct pvr_picture_state *state, struct pvr_rooms *rooms,
    struct pvr_say *say);
/* job: all of it but what it waits for */
enum pvr_result pvr_picture_end(struct pvr_picture *picture, struct pvr_user_job *job, struct pvr_say *say);

#endif /* PVR_PICTURE_H */
