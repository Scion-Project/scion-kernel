/* SPDX-License-Identifier: MIT-0 */
/*
 * A task of a PowerVR 71.x core, up to 128 instances of a shader that run together, on this machine: what the compiler
 * here is tested with, since the phone is not at hand and says little when a shader is wrong.
 *
 * It is stricter than a GPU. A register read before anything was written to it, a result used before the instruction
 * waited for it, an end with stores still on their way, memory the caller does not have, instances that differ where all
 * have to do the same: each stops the run with a sentence that says which. So does whatever this does not know: a guess would make a wrong compiler look right.
 *
 * What the instructions do was found by reading what the vendor's compiler makes of small shaders of known meaning,
 * and by running the same shaders here against the answers a CPU gives. None of its output is in this repository.
 */
#ifndef PVR_SIM_H
#define PVR_SIM_H

#include "pvr_isa.h"

#include <stdbool.h>
#include <stdint.h>

#define PVR_SIM_TEMPS       256u
#define PVR_SIM_LOCALS      16u
#define PVR_SIM_INPUTS      128u
#define PVR_SIM_SHAREDS     512u
#define PVR_SIM_CHAINS      8u
#define PVR_SIM_SPECIALS    64u
#define PVR_SIM_TASK        128u        /* instances */
#define PVR_SIM_RESULTS     128u        /* words a vertex gives */

/* false: there is no such memory */
struct pvr_sim_memory {
	void *owner;
	bool (*read)(void *owner, uint64_t address, void *out, unsigned bytes);
	bool (*write)(void *owner, uint64_t address, const void *in, unsigned bytes);
};

/* which part of the core makes a result: each does its own work in order, none waits for another by itself */
enum pvr_sim_unit { PVR_SIM_ARITHMETIC, PVR_SIM_SLOW, PVR_SIM_MEMORY, PVR_SIM_TEXTURE, PVR_SIM_TEXEL,
	PVR_SIM_VARYING, PVR_SIM_RESULT, PVR_SIM_PIXEL, PVR_SIM_UNITS };
#define PVR_SIM_LATE    PVR_SIM_MEMORY  /* the units from this one on look at their operands some time after they start */

struct pvr_sim_register {
	uint32_t value;
	uint32_t made;                  /* the number of the instruction that wrote it, 0: there from the start */
	uint32_t read[PVR_SIM_UNITS - PVR_SIM_LATE];    /* the last instruction of those units that looks at it */
	uint8_t unit;                   /* enum pvr_sim_unit */
	bool there;                     /* somebody wrote it */
};

/* one instance */
struct pvr_sim {
	struct pvr_sim_memory memory;
	/* NULL, or how often a shader did what Metal leaves open, and Apple's own do: looked at a value nobody gave, at memory
	 * or a level that is not there, at an image it wrote to itself, or at no place at all. It gets 0 then, or what is nearest,
	 * and goes on */
	uint32_t *open;
	struct pvr_sim_register temp[PVR_SIM_TEMPS];
	struct pvr_sim_register local[PVR_SIM_LOCALS];          /* one set for the task: the first instance's */
	uint32_t foreign;               /* a bit a local: what is in it is not what this instance put there */
	struct pvr_sim_register input[PVR_SIM_INPUTS];
	struct pvr_sim_register shared[PVR_SIM_SHAREDS];
	struct pvr_sim_register chain[PVR_SIM_CHAINS];
	struct pvr_sim_register special[PVR_SIM_SPECIALS];
	struct pvr_sim_register predicate;
	bool predicate_of_all;          /* the end of a loop made it, for those held up as well */
	bool predicate_of_float;        /* a float comparison made it: the float instructions after it need no wait */

	uint32_t level;                 /* enum pvr_mask_op: 0 goes on */
	uint32_t levelled;              /* the instruction that made it so */

	uint32_t count;                 /* instructions so far */
	uint32_t most;                  /* stop after this many; 0: a million */
	uint32_t temps;                 /* how many of `temp` it was given; 0: all */
	uint32_t through[PVR_SIM_UNITS];        /* everything up to this instruction of a unit is done */
	uint32_t given[PVR_SIM_UNITS];  /* the last instruction each unit was given */
	uint32_t stored;                /* the last store */
	uint32_t drained;               /* the last fence: what was stored before it is where others look */
	uint32_t fence;                 /* the fence behind the last place where the group met; UINT32_MAX: none yet */
	uint64_t written;               /* the image this instance stored to last, and the fences since then */
	uint64_t placed;                /* the image PVR_TEXEL looked at last */
	uint32_t handle[2];             /* of the image and the sampler the instruction at work was given */
	uint32_t fences;

	/* a fragment, four of them next to each other: x, y, and what the triangle has for it, as enum pvr_plane says, all from
	 * the caller. The simulator knows no tiles: the planes start where PVR_SPECIAL_X and _Y do */
	const uint32_t (*coefficient)[3];
	unsigned coefficients;
	uint32_t *pixel;                /* its storage */
	unsigned pixel_words;
	float slope[3][2];              /* of what the instruction at work looks at, to the right and down */
	bool loose;                     /* Metal's functions ask for slopes where not all four go on, and may get anything: then of
	                                 * what the others last had there. Else that is a mistake */
	float beside[3][2];             /* how far the places of enum pvr_place are from the pixel's middle; the first is 0 */
	uint32_t ordered;               /* a bit an enum pvr_order: it was its turn */
	bool told, kept;                /* it said whether it is there; it is */
	uint32_t gave, depth, samples;  /* ... which of the two it said as well: PVR_RESULT_DEPTH, PVR_RESULT_SAMPLES */
	bool colored;
	/* a vertex */
	uint32_t result[PVR_SIM_RESULTS];
	uint32_t results;
	bool last;                      /* the last result or colour is given */

	uint32_t slot[6][PVR_SIM_UNITS];        /* by enum pvr_issue: the last of each unit that will tell it */

	uint8_t unit;                   /* enum pvr_sim_unit: of the instruction at work */
	bool held;                      /* the task waits for the rest of its group: pvr_sim_go_on() once they are here */
	unsigned at;                    /* the word the run is at, or stopped at */
	const char *wrong;              /* why it stopped; NULL: nothing is */
};

/* a new instance: every register empty, everything through, the memory kept */
void pvr_sim_reset(struct pvr_sim *sim);

/* what was there before the shader starts */
void pvr_sim_give(struct pvr_sim_register *reg, uint32_t value);

/* `n` instances, each reset and given what is its own, from word 0 to the end instruction, or to where they wait for
 * the rest of their group. false: `wrong` and `at` of the first one say what happened */
bool pvr_sim_run_task(struct pvr_sim *sims, unsigned n, const uint32_t *words, unsigned count);
/* ... and on from there */
bool pvr_sim_go_on(struct pvr_sim *sims, unsigned n, const uint32_t *words, unsigned count);

/* one instance alone */
bool pvr_sim_run(struct pvr_sim *sim, const uint32_t *words, unsigned count);

#endif /* PVR_SIM_H */
