/* SPDX-License-Identifier: MIT-0 */
/*
 * How a target's colours are in a pixel's storage while it is drawn to. The core does the last step out of there to the
 * image itself: the order of the components, sRGB's curve and formats like ten bits a component are not in here.
 */
#ifndef PVR_STORAGE_H
#define PVR_STORAGE_H

#include "pvr_graphics.h"
#include "pvr_make_graphics.h"

enum pvr_stores {
	PVR_STORES_NOTHING,             /* no such target, or nothing of it is written */
	PVR_STORES_OVER,                /* a new colour in the place of the old one */
	PVR_STORES_BLENDED,             /* the core puts the two together */
	PVR_STORES_MIXED,               /* ... it cannot: the shader reads the old one (nir_lower_blend) and stores over it */
};

struct pvr_storage {
	enum pvr_pixel_format format;
	uint8_t parts;                  /* components the core stores. 0: the shader makes the words, as the image has them */
	uint8_t words;
	uint8_t at;                     /* the first of them */
	bool blends;                    /* the core can do it in this format */
	bool alpha;                     /* its one component is alpha: `blend` has a red one instead */
	enum pvr_stores how;
	nir_lower_blend_rt blend;
	struct pvr_blended core;        /* PVR_STORES_BLENDED */
};

/* format, parts, words and blends. false: nothing can be drawn to that */
bool pvr_storage_find(enum pipe_format format, struct pvr_storage *storage);
/* all of it (pvr_storage_blend.c) */
bool pvr_storage_target(const struct pvr_target *target, struct pvr_storage *storage);

#endif /* PVR_STORAGE_H */
