/* SPDX-License-Identifier: MIT-0 */
/* A compute shader compiled and run on the simulated core, as the driver and the core's own programs would start it. */
#ifndef PVR_NIR_RUN_H
#define PVR_NIR_RUN_H

#include "pvr_image.h"
#include "pvr_nir.h"
#include "pvr_sampler.h"
#include "pvr_sim.h"

#define RUN_BUFFERS     3u
#define RUN_BYTES       16384u          /* of each buffer */
#define RUN_GROUP_SLOTS 256u
#define RUN_TEXTURES    4u              /* and as many samplers */
#define RUN_TEXELS      131072u         /* bytes of each */

struct run {
	uint8_t buffer[RUN_BUFFERS][RUN_BYTES];
	uint8_t texels[RUN_TEXTURES][RUN_TEXELS];
	struct pvr_image image[RUN_TEXTURES];           /* address: RUN_TEXEL_ADDRESS(n) and on. No width: there is none */
	struct pvr_sampler sampler[RUN_TEXTURES];
	uint8_t *group_memory;
	uint8_t *scratch;
	uint32_t groups[3];
	uint32_t local[3];
	unsigned more_bytes;            /* threadgroup memory a dispatch adds to the shader's own */
	struct pvr_program program;
	const char *wrong;
};

/* where a buffer is for the shader */
#define RUN_ADDRESS(n)  (0x7ffffff000ull + (uint64_t)(n) * 0x100000000ull)

#define RUN_TEXEL_ADDRESS(n)    (0x1200000000ull + (uint64_t)(n) * 0x100000000ull)

/* every group of run->groups, one after the other; the instances of a group take turns at its barriers */
bool run_program(struct run *run);
void run_print(const struct pvr_program *program);

#endif /* PVR_NIR_RUN_H */
