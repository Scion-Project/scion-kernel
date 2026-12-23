/* SPDX-License-Identifier: MIT-0 */
/* What the tests of passes share: memory, targets, a pipeline, and a draw that has everything set. */
#ifndef DRIVER_TEST_SCENE_H
#define DRIVER_TEST_SCENE_H

#include "driver_test.h"

#include "mm_pass.h"
#include "pvr_image_object.h"
#include "pvr_pass_object.h"
#include "pvr_pipeline_object.h"
#include "pvr_starts.h"
#include "../pvr_stream_test.h"

#define SCENE_WIDTH     200u            /* seven tiles, the last not a whole one */
#define SCENE_HEIGHT    70u
#define SCENE_ROW       (208u * 4u)     /* bytes; BGRA8 */
#define SCENE_PIECE     0x10000u        /* bytes of each piece of memory */

enum { SCENE_VERTICES, SCENE_TEXTURE, SCENE_CONSTANTS, SCENE_TARGET, SCENE_OUT, SCENE_INDICES, SCENE_PIECES };

enum { SCENE_FUNCTIONS = 5 };   /* mm_tint_vs, mm_tint_fs, mm_tg_cs, mm_sample_cs, mm_texw_cs */

struct scene {
	struct test_gpu gpu;
	struct mm_air_library *library[SCENE_FUNCTIONS];
	struct mm_air_function *function[SCENE_FUNCTIONS];
	struct mm_bo bo[SCENE_PIECES];
	struct mm_image *texture, *target, *tiles;      /* 16 x 16; the target; one without memory */
	struct mm_sampler *sampler;
	struct mm_pipeline *pipeline;
	struct mm_kernel *groups, *samples, *fills;
	float offset[2], tint[4];                       /* what the draw brings itself */
	uint64_t line;                                  /* what submit() said last: everything up to there */
};

/* whose memory the reader of streams sees (pvr_stream_walk.c); a scene's until it ends */
void scene_reads(struct pvr_fake *fake);
void scene_begin(struct scene *s);
void scene_end(struct scene *s);
/* cleared to a quarter, a half, three quarters, 1; stored */
struct mm_pass_desc scene_pass(const struct scene *s);
struct mm_draw scene_draw(struct scene *s);
/* MM_MSAA=1: passes of four samples a pixel, off unless asked for */
void scene_samples(bool on);
/* the pass ends and is given to the GPU; the kernel's number of its job, 0: it had none */
uint64_t scene_submit(struct scene *s, struct mm_pass *pass);
const struct pvr_user_job *scene_job(const struct scene *s);
/* the first register that has such a word, or -1 */
int scene_register(const struct pvr_program *program, enum pvr_shared_kind kind, uint32_t index);
uint64_t scene_address(const struct registers *r, int at);
/* what a tile's start shader is given: the state of a target, and the colours */
void scene_start_registers(const struct pvr_user_background *b, struct registers *r);
/* the start shader of a pass with one BGRA8 target that is there, which the pass has had made */
const struct pvr_program *scene_start_program(struct scene *s, enum pvr_begins begins, uint8_t at, unsigned target, uint8_t samples_log2);
/* whether the words at a start shader's handle tell of such an image */
bool scene_state_is(const struct registers *r, const struct pvr_program *program, const struct pvr_image *image);

#endif /* DRIVER_TEST_SCENE_H */
