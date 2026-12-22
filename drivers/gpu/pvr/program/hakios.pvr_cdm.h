/* SPDX-License-Identifier: MIT-0 */
/*
 * What a compute job tells a PowerVR 71.x core to do: a list of blocks of eight words in memory, read by its "CDM"
 * unit in order. A dispatch starts a grid of workgroups with one PDS program (hakios.pvr_pds.h); a fence waits for
 * what came before it; the list ends with a fence that says so. Plain C with no kernel headers
 * (tools/pvr_program_test.c).
 *
 * Sources: a dispatch's fields from the Pixel 10 Pro port's native/metal/streams (Anders Madsen, MIT; see NOTICE); the
 * fences, the end and the room for a workgroup's setup measured on lists the stock driver writes for shaders of this
 * project's own.
 */
#ifndef _HAKIOS_PVR_CDM_H_
#define _HAKIOS_PVR_CDM_H_

#include <stdint.h>

#define PVR_CDM_WORDS           8u
#define PVR_CDM_TASK            128u            /* shader instances one task of the hardware holds */
#define PVR_CDM_SIDE_BY_SIDE    8u              /* workgroups in one task, when they fit */

/* the first word */
#define PVR_CDM_ANYWHERE        (1u << 0)       /* on whichever shader processor is free */
#define PVR_CDM_DATA_SHIFT      1u              /* the program's data, in fours of words */
#define PVR_CDM_VARIABLES_SHIFT 7u              /* its variables, in eights */
#define PVR_CDM_INPUTS_SHIFT    12u             /* a shader's input registers, in twos */
#define PVR_CDM_WAIT            (1u << 27)      /* fences: everything before it first */
#define PVR_CDM_END             (1u << 28)      /* ... and nothing comes after it */
#define PVR_CDM_FENCE           (3u << 30)
/* the second, below the data's address */
#define PVR_CDM_ALL_PROCESSORS  (1u << 1)
#define PVR_CDM_FENCE_DATA      (1u << 2)
/* the seventh */
#define PVR_CDM_SETUP_SHIFT     11u             /* registers a workgroup's setup may fill, in twos */
#define PVR_CDM_INSTANCES_SHIFT 25u

struct pvr_dispatch {
	uint32_t data, code;                    /* the PDS program: offsets in its heap, multiples of 16 */
	uint32_t data_words;
	uint32_t inputs;                        /* registers it fills for each instance */
	uint32_t groups[3];                     /* how many workgroups each way, 1 and up */
	uint32_t local[3];                      /* how many instances each way in one */
};

/* 0, or -1 with nothing written: a grid or a program the block cannot say */
static inline int
pvr_cdm_dispatch(uint32_t out[PVR_CDM_WORDS], const struct pvr_dispatch *d)
{
	uint32_t instances = 1;

	if (((d->data | d->code) & 15) != 0 || d->data_words == 0 || d->data_words > 192 || d->inputs > 254) {
		return -1;
	}
	for (uint32_t i = 0; i < 3; i++) {
		if (d->groups[i] == 0 || d->local[i] == 0 || d->local[i] > PVR_CDM_TASK / instances) {
			return -1;
		}
		instances *= d->local[i];
	}
	instances *= PVR_CDM_SIDE_BY_SIDE;
	out[0] = PVR_CDM_ANYWHERE | ((d->data_words + 3) / 4) << PVR_CDM_DATA_SHIFT | 1u << PVR_CDM_VARIABLES_SHIFT |
	    ((d->inputs + 1) / 2) << PVR_CDM_INPUTS_SHIFT;
	out[1] = d->data;
	out[2] = d->code;
	out[3] = d->groups[0] - 1;
	out[4] = d->groups[1] - 1;
	out[5] = d->groups[2] - 1;
	out[6] = (instances < PVR_CDM_TASK ? instances : 0) << PVR_CDM_INSTANCES_SHIFT | 2u << PVR_CDM_SETUP_SHIFT;
	out[7] = (d->local[0] - 1) << 20 | (d->local[1] - 1) << 10 | (d->local[2] - 1);
	return 0;
}

/* data, code: the fence's own PDS program, four words of data. `end`: the list is over behind it */
static inline void
pvr_cdm_fence(uint32_t out[PVR_CDM_WORDS], uint32_t data, uint32_t code, int end)
{
	out[0] = PVR_CDM_FENCE | PVR_CDM_WAIT | (end ? PVR_CDM_END : 0) | 1u << PVR_CDM_DATA_SHIFT;
	out[1] = data | PVR_CDM_FENCE_DATA | (end ? PVR_CDM_ALL_PROCESSORS : 0);
	out[2] = code;
	out[3] = out[4] = out[5] = 0;
	out[6] = PVR_CDM_SIDE_BY_SIDE << PVR_CDM_INSTANCES_SHIFT;
	out[7] = 0;
}

#endif /* _HAKIOS_PVR_CDM_H_ */
