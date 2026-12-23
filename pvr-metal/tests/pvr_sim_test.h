/* SPDX-License-Identifier: MIT-0 */
/* What the parts of the simulator's test share: a shader put together one instruction at a time, run, looked at. */
#ifndef PVR_SIM_TEST_H
#define PVR_SIM_TEST_H

#include "pvr_constants.h"
#include "pvr_make.h"
#include "pvr_sim_parts.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern unsigned checks;

#define CHECK(c) do { \
	checks++; \
	if (!(c)) { \
		fprintf(stderr, "%s: line %d: %s\n", __FILE__, __LINE__, #c); \
		exit(1); \
	} \
} while (0)

#define MEMORY_AT       0x81fffffff0ull /* the lower word runs over within it */
#define MEMORY_WORDS    16u
#define PROGRAM_WORDS   512u

extern uint32_t memory_words[MEMORY_WORDS];
extern struct pvr_sim sim;
extern uint32_t program[PROGRAM_WORDS];
extern unsigned program_words;

static inline struct pvr_register temp(uint32_t i) { return pvr_register(PVR_BANK_TEMP, i); }
static inline struct pvr_register local(uint32_t i) { return pvr_register(PVR_BANK_LOCAL, i); }
static inline struct pvr_register chain(uint32_t i) { return pvr_register(PVR_BANK_CHAIN, i); }
static inline struct pvr_register shared(uint32_t i) { return pvr_register(PVR_BANK_SHARED, i); }
/* one the core has ready */
struct pvr_register number(uint32_t value);

/* an empty program, the address of the memory in shared 0 and 1, `n` temporaries filled */
void start(unsigned n, const uint32_t *values);
void put(struct pvr_instruction in);
void put_with(struct pvr_instruction in, uint32_t issue, uint32_t fine, uint32_t sync);
void end(uint32_t sync);
/* the program for one instance; stops: it has to stop, and say this */
bool run(void);
void stops(const char *why);

/* pvr_sim_test_task.c */
void test_task(void);
/* pvr_sim_test_texture.c */
void test_textures(void);
/* pvr_sim_test_graphics.c */
void test_graphics(void);

#endif /* PVR_SIM_TEST_H */
