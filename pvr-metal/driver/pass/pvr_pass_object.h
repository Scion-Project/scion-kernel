/* SPDX-License-Identifier: MIT-0 */
/*
 * A pass while it is written, and until the GPU is through with it (struct mm_pass of native-metal's mm_pass.h): a picture
 * and its draws, or a run of dispatches. Passes come back to their device and are used again, so a frame like the one
 * before it allocates nothing.
 */
#ifndef PVR_PASS_OBJECT_H
#define PVR_PASS_OBJECT_H

#include "mm_pass.h"

#include "pvr_blocks.h"
#include "pvr_device.h"
#include "pvr_image_object.h"
#include "pvr_hazards.h"
#include "pvr_pass_parts.h"
#include "pvr_picture.h"
#include "support/uses.h"

#define PVR_PASS_LENT   (MM_MAX_COLORS + 3u)    /* memory for targets that have none, depth, stencil, and groups */
#define PVR_COPY_SAME   128u            /* bytes: data set with a draw is looked at up to that, and not copied again if it is the same */

/* a target as the pass has it; pixel PVR_PIXEL_NONE: there is none */
struct pvr_pass_target {
	const struct mm_image *image;
	struct pvr_extent extent;               /* the level that is drawn to */
	uint16_t format;                        /* MTLPixelFormat of its memory */
	uint8_t at;                             /* its first word in a pixel's storage: a pipeline has to have the same */
	uint8_t load, store;
	bool memoryless;
};

/* what a stage was given with setBytes: last */
struct pvr_copy {
	uint32_t bytes;                         /* 0: nothing that can be compared */
	uint64_t gpu;
	uint8_t data[PVR_COPY_SAME];
};

struct mm_pass {
	struct mm_device *device;
	struct mm_pass *next;                   /* of those nobody uses */
	/* they keep their memory from one use of the pass to the next */
	struct mm_uses uses;                    /* what the pass reads and writes, */
	struct mm_uses early;                   /* ... and what of that its vertices do */
	struct pvr_parts parts;                 /* jobs of a compute pass that go before ->work.job */

	/* from here on zeros when a pass begins */
	uint64_t turn;
	struct pvr_own own;
	struct pvr_work work;
	struct mm_bo lent[PVR_PASS_LENT];
	unsigned n_lent;
	bool compute, ended;
	struct mm_draw_stats drawn;
	uint32_t width, height;
	uint8_t samples_log2;                   /* of a pixel: a pipeline has to have the same */
	struct pvr_pass_target target[MM_MAX_COLORS];
	bool has_depth, has_stencil;
	union {
		struct {
			struct pvr_picture picture;
			struct pvr_encoder encoder;
			const struct mm_pipeline *pipeline;     /* the last draw's */
		};
		struct {
			struct pvr_grid grid;
			struct pvr_bindings bindings;
			struct pvr_extent group;                /* memory of the groups */
			struct pvr_wrote wrote;                 /* by the dispatches in ->grid */
		};
	};
	struct pvr_copy copy[2][MM_MAX_BUFFERS];        /* vertices and groups, fragments */
};

/* Memory for as long as the pass is there, not zeros. 0, with the error set: there is none */
uint64_t pvr_pass_lend(struct mm_pass *pass, uint64_t bytes);
/* the end of a call into stream/: true when it is to be made again. *result is PVR_NO: the error is set, `what` being it */
bool pvr_pass_again(struct mm_pass *pass, enum pvr_result *result, struct pvr_say *say, const char *what);

/* the picture's targets, and the shaders that start its tiles. False: the error is set */
bool pvr_pass_targets(struct mm_pass *pass, const struct mm_pass_desc *desc);

#endif /* PVR_PASS_OBJECT_H */
