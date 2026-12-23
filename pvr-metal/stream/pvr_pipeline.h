/* SPDX-License-Identifier: MIT-0 */
/*
 * Shaders put where the core can run them, and what starts them: everything about a pipeline that is the same for each
 * draw, written once. Neither changes afterwards, so any number of threads can draw with them.
 */
#ifndef PVR_PIPELINE_H
#define PVR_PIPELINE_H

#include "pvr_program.h"
#include "pvr_room.h"

#include "hakios.pvr_launch.h"
#include "hakios.pvr_vdm.h"

struct pvr_shader {
	const struct pvr_program *program;      /* has to stay; its words and tables are copied and need not */
	uint32_t code;                          /* an offset in the shaders' heap */
	uint64_t tables;
	uint32_t shared_code;                   /* the program that fills its shared registers: an offset in the programs' heap */
	uint32_t shared_loads;                  /* ... in so many parts, whose addresses every draw brings; 0: it has none */
	uint32_t scratch;                       /* pvr_scratch() of what it needs, or 0 */
};

/* PVR_NO: the compiler gave no program (->wrong), or it wants more shared registers or scratch than there are */
enum pvr_result pvr_shader_place(struct pvr_shader *shader, const struct pvr_program *program, struct pvr_rooms *rooms, struct pvr_say *say);

struct pvr_pipeline {
	const struct pvr_shader *vertex, *fragment;
	uint32_t vertex_code, vertex_data, vertex_data_words;
	uint32_t record;                        /* number of the record that starts the fragment shader */
	uint8_t samples_log2;
	bool nothing;                           /* the vertices are run for what they store, and nothing is drawn */
};

/* The registers of one draw: the words are put into memory, and the program that loads them gets its data. The offset of
 * that; pvr_shared_need() says what has to be free. shader->shared_loads is not 0 */
void pvr_shared_need(struct pvr_need *need, const struct pvr_shader *shader);
uint32_t pvr_shared_put(struct pvr_rooms *rooms, const struct pvr_shader *shader, const uint32_t *word);
/* registers `first` to `end` of words that start at `gpu`, in parts no longer than one load; how many those are */
uint32_t pvr_shared_split(struct pvr_load *load, uint64_t gpu, uint32_t first, uint32_t end);

/*
 * vertex: compiled for that very fragment shader (struct pvr_vertex_state). fragment: a shader that does nothing where Metal
 * has none. Both have to stay. A shader that needs something there are no words for yet is refused by name.
 */
struct pvr_pipeline_state {
	const struct pvr_shader *vertex, *fragment;
	uint8_t samples_log2;
	bool nothing;
};
enum pvr_result pvr_pipeline_make(struct pvr_pipeline *pipeline, const struct pvr_pipeline_state *state, struct pvr_rooms *rooms,
    struct pvr_say *say);

#endif /* PVR_PIPELINE_H */
