/* SPDX-License-Identifier: MIT-0 */
/*
 * What the parts of the streams' test share: memory at the GPU's addresses, and a reader of what was written there. The
 * reader knows the core's words from the description of what was measured, not from the makers it looks after.
 */
#ifndef PVR_STREAM_TEST_H
#define PVR_STREAM_TEST_H

#include "pvr_draw.h"
#include "pvr_grid.h"
#include "pvr_picture.h"
#include "pvr_stream_check.h"

#include <string.h>

uint32_t random_below(uint32_t n);

/* -- memory (pvr_stream_memory.c) -- */

#define PIECE   PVR_ROOM_LEAST          /* bytes of a room: the least there may be */

/* everything forgotten, and a first piece of each kind */
void memory_begin(struct pvr_rooms *rooms);
/* another piece of `kind` */
void memory_more(struct pvr_rooms *rooms, enum pvr_room_kind kind);
/* the words at a GPU address: somebody has to have written there, all of them */
const uint32_t *memory_at(uint64_t gpu, uint32_t words);
const uint32_t *memory_in(enum pvr_room_kind kind, uint32_t offset, uint32_t words);
/* words of the caller's own in memory shaders read */
uint64_t memory_put(const uint32_t *words, uint32_t n);

/* call until there was room for it; what does not fit must not have written anything */
#define WITH_ROOM(rooms, result, call) do { \
	struct pvr_say say_ = { 0 }, *const say = &say_; \
	struct pvr_rooms was_ = *(rooms); \
	while (((result) = (call)) == PVR_FULL) { \
		CHECK(memcmp(&was_, (rooms), sizeof(was_)) == 0); \
		memory_more((rooms), say->full); \
		was_ = *(rooms); \
	} \
	if ((result) != PVR_OK) { CHECK(say->why != NULL); } \
} while (0)

/* -- small programs (pvr_stream_walk.c) -- */

struct registers {
	uint32_t n;                             /* as many as the one who starts the program says, in the unit's steps */
	uint32_t word[512];
	uint8_t there[512];
};
/* the program that fills shared registers: no register twice, none from memory that is not there */
void walk_loads(struct registers *r, uint32_t code, uint32_t data, uint32_t data_words);

/* -- draws -- */

struct seen {
	uint32_t scissor[2], viewport[2], bias[3], samples;
	uint32_t state[PVR_PPP_WORDS_MOST], state_words;
	struct registers vertex, fragment;
	uint32_t vertex_code, vertex_data, vertex_data_words, outputs, inputs;
	uint32_t record[PVR_RECORD_WORDS];
	uint32_t shape, restart, high;          /* the primitive's two words */
	bool indexed, wide;
	uint64_t indices, arguments;            /* arguments: where the numbers are */
	uint32_t index_bytes;
	uint32_t numbers[5];                    /* count, instances, first, base or first instance, first instance */
};
/* each draw of the list, in order; how many there were */
uint32_t walk_draws(uint64_t root, uint32_t tiles_x, uint32_t tiles_y, void (*draw)(const struct seen *seen, uint32_t n, void *with), void *with);

/* -- dispatches -- */

struct seen_dispatch {
	uint32_t groups[3], size[3], block[PVR_CDM_WORDS];
	uint64_t arguments;
	struct registers shared;
	uint32_t shared_blocks;                 /* since the last dispatch */
	uint32_t fences, flushes;               /* ... likewise */
	uint32_t shader, temps_high, setup, setup_temps_high;   /* from the program's data */
	bool ids, own, meets;
};
uint32_t walk_grid(uint64_t list, const struct pvr_grid_parts *parts, void (*dispatch)(const struct seen_dispatch *seen, uint32_t n, void *with),
    void *with, uint32_t *fences_at_the_end);

/* -- programs that are not there: words nobody runs, and registers whose values are easily told -- */

struct fake {
	struct pvr_program program;
	uint32_t words[300];
	struct pvr_shared shared[PVR_SHAREDS_MOST];
	uint32_t tables[8];
};
/* buffers, their sizes and numbers in `n` registers */
void fake_make(struct fake *fake, uint32_t seed, uint32_t n);
/* a vertex shader for a fragment shader: some words of each kind */
void fake_link(struct fake *vertex, struct fake *fragment, uint32_t smooth, uint32_t flat, uint32_t linear);
void fake_bindings(struct pvr_bindings *b, uint32_t seed);
/* the registers are what the program asked for */
void fake_look(const struct registers *r, const struct fake *fake, const struct pvr_shader *shader, const struct pvr_bindings *b);

/* -- the parts -- */

void test_bindings(void);
void test_shaders(void);
void test_draws(void);
void test_pictures(void);
void test_grids(void);

#endif /* PVR_STREAM_TEST_H */
