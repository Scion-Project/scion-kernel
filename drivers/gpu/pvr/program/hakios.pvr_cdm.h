/* SPDX-License-Identifier: MIT-0 */
/*
 * What a compute job tells a PowerVR 71.x core to do: a list of blocks of eight words in memory, read by its "CDM"
 * unit in order. A dispatch starts a grid of workgroups with one PDS program (hakios.pvr_pds.h); what fills the shared
 * registers of the dispatches behind it is a block of its own; a fence waits for what came before it; the list ends with
 * a fence that says so. Plain C with no kernel headers (tools/pvr_program_test.c).
 *
 * Sources: a dispatch's fields from the Pixel 10 Pro port's native/metal/streams (Anders Madsen, MIT; see NOTICE); how many
 * workgroups may run at once when they wait for all of themselves, from FreeSilicon's Mesa driver (MIT, pull request 330 of
 * github.com/freesilicon/mesa: measured on this core); all else measured on lists the stock driver writes for shaders of
 * this project's own.
 */
#ifndef _HAKIOS_PVR_CDM_H_
#define _HAKIOS_PVR_CDM_H_

#include <stdint.h>

#define PVR_CDM_WORDS           8u              /* a block, but for these two */
#define PVR_CDM_INDIRECT_WORDS  7u
#define PVR_CDM_LINK_WORDS      2u
#define PVR_CDM_PIECE_BYTES     2048u           /* of a list: as long as the stock driver makes them */
#define PVR_CDM_TASK            128u            /* shader instances one task of the hardware holds */
#define PVR_CDM_SIDE_BY_SIDE    8u              /* workgroups in one task, when they fit */
#define PVR_CDM_SIDE_BY_SIDE_OWN 2u             /* ... of those that have memory of their own */
#define PVR_CDM_GROUP_MOST      1024u           /* instances of one workgroup, in as many tasks as it takes */
#define PVR_CDM_SHARED_ROOM     128u            /* units of PVR_CDM_SHARED_UNIT that all workgroups of a shader processor share */
#define PVR_CDM_HALF_TEMPS      480u            /* temporary registers in each of the two halves tasks get them from */
#define PVR_CDM_TASK_TEMPS      8u              /* ... in pieces of so many */
#define PVR_CDM_GROUPS          (9u * 128u)     /* workgroups with memory of their own that run at once, at most */

/* the first word */
#define PVR_CDM_ANYWHERE        (1u << 0)       /* on whichever shader processor is free */
#define PVR_CDM_DATA_SHIFT      1u              /* the program's data, in fours of words */
#define PVR_CDM_VARIABLES_SHIFT 7u              /* its variables, in eights */
#define PVR_CDM_INPUTS_SHIFT    12u             /* a shader's input registers, in twos */
#define PVR_CDM_WHOLE           (1u << 20)      /* a task has nothing but instances of one workgroup in it */
#define PVR_CDM_WAIT            (1u << 27)      /* fences: everything before it first */
#define PVR_CDM_END             (1u << 28)      /* ... and nothing comes after it */
#define PVR_CDM_ARGUMENTS       (1u << 29)      /* how many workgroups there are is in memory */
#define PVR_CDM_LINK            (1u << 30)      /* the list goes on elsewhere */
#define PVR_CDM_FENCE           (3u << 30)
/* the second, below the data's address */
#define PVR_CDM_ALL_PROCESSORS  (1u << 1)
#define PVR_CDM_AFTER_PROGRAMS  (1u << 2)       /* once the programs before it are through */
#define PVR_CDM_AFTER_SHADERS   (2u << 2)       /* ... and the shaders */
/* the seventh */
#define PVR_CDM_SHARED_SHIFT    0u              /* shared registers, in sixteens */
#define PVR_CDM_SHARED_UNIT     16u
#define PVR_CDM_SETUP           (2u << 11)      /* every workgroup is set up first (PVR_PDS_UNLESS_SETUP) */
#define PVR_CDM_INSTANCES_SHIFT 25u

struct pvr_dispatch {
	uint32_t data, code;                    /* the PDS program: offsets in its heap, multiples of 16 */
	uint32_t data_words;
	uint32_t inputs;                        /* registers it fills for each instance */
	uint32_t temps;                         /* registers of its own that the shader has for each */
	uint32_t groups[3];                     /* how many workgroups each way, 1 and up */
	uint64_t arguments;                     /* not 0: three words there are ->groups; nothing in this list may write them */
	uint32_t local[3];                      /* how many instances each way in one */
	int own;                                /* a workgroup has memory of its own, which its setup writes to */
	int meets;                              /* the shader waits for all of a workgroup that is in several tasks */
};

/*
 * Shared registers of a workgroup in units, for how many fit beside each other. A workgroup in several tasks that waits for
 * all of itself needs them all to run: the core starts the next workgroup as soon as there are shared registers for it, and
 * if tasks of several take the last temporary registers while each waits for a task that has none, nothing goes on. The
 * firmware then gives the job up, and says it was done. So each takes as many shared registers as leaves room for no more
 * workgroups than can all get to their end.
 */
static inline uint32_t
pvr_cdm_shared_units(const struct pvr_dispatch *d, uint32_t instances)
{
	const uint32_t tasks = (instances + PVR_CDM_TASK - 1) / PVR_CDM_TASK, own = d->own != 0, registers = d->temps + d->inputs;
	const uint32_t each = registers == 0 ? PVR_CDM_TASK_TEMPS : (registers + PVR_CDM_TASK_TEMPS - 1) & ~(PVR_CDM_TASK_TEMPS - 1);
	const uint32_t fit = PVR_CDM_HALF_TEMPS / each;
	uint32_t groups;

	if (!d->meets || tasks < 2) {
		return own;
	}
	/* all but one task of every workgroup may be waiting, and there is still room for one more */
	groups = fit > tasks ? (fit - 1) / (tasks - 1) : 1;
	return PVR_CDM_SHARED_ROOM / (groups + 1) + 1;
}

/* how many words it became; 0 with nothing written: a grid or a program the block cannot say */
static inline uint32_t
pvr_cdm_dispatch(uint32_t out[PVR_CDM_WORDS], const struct pvr_dispatch *d)
{
	uint32_t instances = 1, together, whole, n = 3;

	if (((d->data | d->code) & 15) != 0 || d->data_words == 0 || d->data_words > 192 || d->inputs > 254 || (d->arguments & 3) != 0 ||
	    d->arguments >> 48 != 0) {
		return 0;
	}
	for (uint32_t i = 0; i < 3; i++) {
		if ((d->arguments == 0 && d->groups[i] == 0) || d->local[i] == 0 || d->local[i] > PVR_CDM_GROUP_MOST / instances) {
			return 0;
		}
		instances *= d->local[i];
	}
	whole = instances % PVR_CDM_TASK == 0 || (d->meets && instances > PVR_CDM_TASK);
	together = instances * (d->own ? PVR_CDM_SIDE_BY_SIDE_OWN : PVR_CDM_SIDE_BY_SIDE);
	out[0] = PVR_CDM_ANYWHERE | ((d->data_words + 3) / 4) << PVR_CDM_DATA_SHIFT | 1u << PVR_CDM_VARIABLES_SHIFT |
	    ((d->inputs + 1) / 2) << PVR_CDM_INPUTS_SHIFT | (whole ? PVR_CDM_WHOLE : 0) | (d->arguments != 0 ? PVR_CDM_ARGUMENTS : 0);
	out[1] = d->data;
	out[2] = d->code;
	if (d->arguments != 0) {
		out[n++] = (uint32_t)(d->arguments >> 32);
		out[n++] = (uint32_t)d->arguments;
	} else {
		out[n++] = d->groups[0] - 1;
		out[n++] = d->groups[1] - 1;
		out[n++] = d->groups[2] - 1;
	}
	out[n++] = (together < PVR_CDM_TASK ? together : 0) << PVR_CDM_INSTANCES_SHIFT | PVR_CDM_SETUP |
	    pvr_cdm_shared_units(d, instances) << PVR_CDM_SHARED_SHIFT;
	out[n++] = (d->local[0] - 1) << 20 | (d->local[1] - 1) << 10 | (d->local[2] - 1);
	return n;
}

/* a program that runs once: it fills shared registers and may start a shader that has them. `after`: PVR_CDM_AFTER_... or 0 */
static inline void
pvr_cdm_once(uint32_t out[PVR_CDM_WORDS], uint32_t data, uint32_t code, uint32_t data_words, uint32_t registers, uint32_t after)
{
	out[0] = ((data_words + 3) / 4) << PVR_CDM_DATA_SHIFT;
	out[1] = data | PVR_CDM_ALL_PROCESSORS | after;
	out[2] = code;
	out[3] = out[4] = out[5] = 0;
	out[6] = 1u << PVR_CDM_INSTANCES_SHIFT | ((registers + PVR_CDM_SHARED_UNIT - 1) / PVR_CDM_SHARED_UNIT) << PVR_CDM_SHARED_SHIFT;
	out[7] = 0;
}

/* data, code: the fence's own PDS program, four words of data. `end`: the list is over behind it */
static inline void
pvr_cdm_fence(uint32_t out[PVR_CDM_WORDS], uint32_t data, uint32_t code, int end)
{
	out[0] = PVR_CDM_FENCE | PVR_CDM_WAIT | (end ? PVR_CDM_END : 0) | 1u << PVR_CDM_DATA_SHIFT;
	out[1] = data | PVR_CDM_AFTER_PROGRAMS | (end ? PVR_CDM_ALL_PROCESSORS : 0);
	out[2] = code;
	out[3] = out[4] = out[5] = 0;
	out[6] = PVR_CDM_SIDE_BY_SIDE << PVR_CDM_INSTANCES_SHIFT;
	out[7] = 0;
}

/* to: a multiple of 4 */
static inline void
pvr_cdm_link(uint32_t out[PVR_CDM_LINK_WORDS], uint64_t to)
{
	out[0] = PVR_CDM_LINK | (uint32_t)(to >> 32);
	out[1] = (uint32_t)to;
}

#endif /* _HAKIOS_PVR_CDM_H_ */
