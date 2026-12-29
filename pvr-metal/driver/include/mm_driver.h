/* SPDX-License-Identifier: MIT-0 */
/*
 * What the object layer every GPU shares (native-metal) takes from the PowerVR's driver: its name, what the device says
 * of itself, its limits, and the state objects as this driver keeps them. Every GPU's driver has a header of this name.
 */
#ifndef MM_DRIVER_H
#define MM_DRIVER_H

#include <stdbool.h>
#include <stdint.h>

/* what every refusal and log line starts with */
#define MM_DRIVER               "pvr-metal"
#define MM_DEVICE_NAME          "PowerVR DXT-48-1536 (" MM_DRIVER ")"
#define MM_DEVICE_VENDOR        "Imagination Technologies"
#define MM_GPU_CORES            1               /* the SoC has one, of several shader clusters */

#define MM_MAX_BUFFER_LENGTH    (1ull << 30)    /* half of what a shader can count to in its 32 bits of offset */
/* bytes: where an image in rows begins, and what its rows are a multiple of. The core itself wants 16 bytes, and an even number of pixels a row to draw to
 * (csbgen/rogue/texstate.xml, pbestate.xml). iOS lays its IOSurfaces out in rows of 64: a layer whose rows are no multiple of what is said here, Core
 * Animation leaves out without a word */
#define MM_LINEAR_ALIGN         64
#define MM_IMAGES_IN_ROWS       0               /* only textures of one level are; the rest is as state/pvr_layout.h has it */
#define MM_MAX_TEXTURE_SIDE     16384
#define MM_THREADS_PER_GROUP    1024            /* PVR_CDM_GROUP_MOST of hakios.pvr_cdm.h */
#define MM_EXECUTION_WIDTH      32              /* a SIMD-group of the compiler: PVR_SIMD_WIDTH */
#define MM_THREADGROUP_MEMORY   32768           /* it is ordinary memory here; as much as Apple's own GPUs say */

#define MM_MAX_TEXTURES         32              /* of a function: what Metal lets every GPU have since Apple6, and as many as a mask has bits */
#define MM_FILL_LINES           0
#define MM_NO_FILL_LINES        "what the core is told for the outlines of triangles is not known yet"
/* why a format is no colour attachment, where the format's own entry does not say */
#define MM_NOT_A_TARGET         "the core cannot store such pixels"

/* An attachment's blending in Metal's own numbers: the fragment shader is compiled to do all of it */
struct mm_blend_state {
	bool set;                       /* false: not blended, everything written */
	bool blends;
	uint8_t color_mask;             /* red 1, green 2, blue 4, alpha 8 */
	uint8_t operation[2];           /* MTLBlendOperation: of the colours, of alpha */
	uint8_t source[2], destination[2];      /* MTLBlendFactor */
};

/* one side's, in Metal's numbers */
struct mm_stencil_side {
	uint8_t compare, fails, depth_fails, passes;
	uint8_t read_mask, write_mask;
};

struct mm_depth_stencil {
	uint8_t compare;                /* MTLCompareFunction */
	bool writes;
	bool stencil;                   /* one of the sides does something */
	struct mm_stencil_side front, back;
};

#endif /* MM_DRIVER_H */
