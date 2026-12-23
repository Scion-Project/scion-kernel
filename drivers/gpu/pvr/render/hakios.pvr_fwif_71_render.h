/* SPDX-License-Identifier: MIT-0 */
/*
 * What the firmware of the PowerVR core 71.2.2448.1212 reads and writes to draw: the lists of pages the core sorts
 * triangles into, what it keeps of a picture between its two halves, and the messages about both. Numbers only, for
 * interface version 41 (DDK 26.1) and no other, as hakios.pvr_fwif_71_job.h, which has the rest of a job.
 *
 * Source: sizes and offsets computed from Google's dual MIT/GPL kernel module for this core (used under MIT, see
 * NOTICE); which list is which, and what a job's fences hold, measured on the stock driver.
 */
#ifndef _HAKIOS_PVR_FWIF_71_RENDER_H_
#define _HAKIOS_PVR_FWIF_71_RENDER_H_

#define PVR71_ENGINE_GEOMETRY   2u
#define PVR71_ENGINE_FRAGMENT   3u

/* the two contexts that draw are one block: the firmware goes from one to the other by the distance */
#define PVR71_RC_GEOMETRY       0x0u
#define PVR71_RC_FRAGMENT       PVR71_SZ_CONTEXT
#define PVR71_CX_DEADLINE       0x48u           /* ms a job may take; a drawing context has none */
#define PVR71_CX_NO_DEADLINE    0xffffffffu
#define PVR71_CX_LISTS_STATE    0xf0u           /* geometry, 64-bit: where an interrupted job's lists are kept */
#define PVR71_CX_TILER_STATE    0xf8u           /* ... and the tiler's part */
#define PVR71_CX_PIXEL_STATE    0xf0u           /* fragment */
#define PVR71_LISTS_STATE_BYTES 0x200u
#define PVR71_PIXEL_STATE_BYTES 0x2000u

/* commands in their rings */
#define PVR71_JOB_GEOMETRY      0x2abc80c9u
#define PVR71_JOB_FRAGMENT      0x2abc80cbu
#define PVR71_JOB_SPILL         0x2abc80ccu     /* colours what there is when the lists are full; the one above ends the picture */
#define PVR71_JOB_FENCE_SPILL   0x2abc00d7u     /* a fence that JOB_SPILL does not wait at */
#define PVR71_PJ_NUMBER         0u              /* words at the start of all three */
#define PVR71_PJ_TARGET         1u
#define PVR71_PJ_LET_GO         0x28u           /* geometry: a word and the value at which the target is free again */

/* a list of free pages as the firmware knows it */
#define PVR71_SZ_FREELIST       0x48u
#define PVR71_FL_TABLE          0x0u            /* 64-bit GPU addresses */
#define PVR71_FL_STATE          0x8u
#define PVR71_FL_MOST           0x18u
#define PVR71_FL_GROW           0x1cu
#define PVR71_FL_CURRENT        0x20u
#define PVR71_FL_ID             0x28u           /* 64-bit */
#define PVR71_FL_GROW_PENDING   0x30u
#define PVR71_FL_READY          0x34u

/* ... and as the core does: 32 bytes */
#define PVR71_FS_BYTES          0x20u
#define PVR71_FS_BASE           0x0u            /* 64-bit, a multiple of 32: the first entry the core may use */
#define PVR71_FS_TOP            0x8u            /* the last one, counted from there */
#define PVR71_FS_LINE           0x80u           /* a line of the GPU's cache */

/* what is kept of a picture's triangles */
#define PVR71_SZ_TARGET         0x100u
#define PVR71_TG_CORE_STATE     0x50u           /* 64-bit: the core's own block, below */
#define PVR71_TG_LISTS          0x58u           /* two pointers: the target's own list, then the one for everybody */
#define PVR71_TG_FLAGS          0x6cu
#define PVR71_TG_HAS_TRIANGLES  0x4u
#define PVR71_TG_DISCARD        0x800u          /* a reset broke it: the pixels of it are not to be drawn */
#define PVR71_TG_UNUSED         0x1000u
#define PVR71_TG_LAYERS         0x8cu           /* how many there can be: 1 */
#define PVR71_TG_TAILS          0x98u           /* 64-bit: where each tile's list ends */
#define PVR71_TG_COUNTERS       0xc0u           /* the firmware's: jobs that came and jobs that went */
#define PVR71_TS_BYTES          0x100u
#define PVR71_TS_USED           0x8u            /* 64-bit: in the core's own block, the list of pages in use */

/* commands on the kernel's ring, and the firmware's side of it */
#define PVR71_CMD_CLEAN_UP      0x2abc0069u     /* what, and its address: the firmware lets go of it */
#define PVR71_CLEAN_CONTEXT     0u
#define PVR71_CLEAN_TARGET      1u
#define PVR71_CLEAN_TARGET_LAST 2u              /* ... and its own list */
#define PVR71_CLEAN_LIST        3u
#define PVR71_RTN_BUSY          0x2u            /* beside "executed": not yet, ask again */
#define PVR71_CMD_LIST_GROWN    0x2abc006cu     /* the list, how many pages came, how many there are, how many are ready */
#define PVR71_CMD_LISTS_REBUILT 0x2abc006du     /* how many, a word, and their 64-bit ids */
#define PVR71_LIST_FAILED       0x80000000u     /* in an id's upper half: that one was not */
#define PVR71_LISTS_AT_ONCE     12u
#define PVR71_CMD_KICK_PICTURE  0x2abc0071u     /* PVR71_CMD_KICK's seven words twice: geometry, fragment */

/* the second catalogue in an address space's block, for the core's own lists */
#define PVR71_MC_ROOT_PAGES_PA  0x38u           /* 64-bit */

#endif /* _HAKIOS_PVR_FWIF_71_RENDER_H_ */
