/* SPDX-License-Identifier: MIT-0 */
/* A shader compiled and run on the simulated core, as the driver and the core's own programs would start it. */
#ifndef PVR_NIR_RUN_H
#define PVR_NIR_RUN_H

#include "pvr_image.h"
#include "pvr_nir.h"
#include "pvr_sampler.h"
#include "pvr_sim.h"

#define RUN_BUFFERS     4u
#define RUN_BYTES       16384u          /* of each buffer */
#define RUN_GROUP_SLOTS 256u
#define RUN_TEXTURES    4u              /* and as many samplers */
#ifndef RUN_TEXELS
#define RUN_TEXELS      131072u         /* bytes of each */
#endif

struct run {
	uint8_t buffer[RUN_BUFFERS][RUN_BYTES];
	uint8_t texels[RUN_TEXTURES][RUN_TEXELS];
	struct pvr_image image[RUN_TEXTURES];           /* address: RUN_TEXEL_ADDRESS(n) and on. No width: there is none */
	uint32_t in_a_row[RUN_TEXTURES];                /* not 0: it is a texture buffer of as many texels */
	struct pvr_sampler sampler[RUN_TEXTURES];
	uint8_t *group_memory;
	uint8_t *scratch;
	uint32_t groups[3];
	uint32_t local[3];
	unsigned more_bytes;            /* threadgroup memory a dispatch adds to the shader's own */
	float blend[4];                 /* the constant colour */
	struct pvr_program program;
	const char *wrong;
};

/* where a buffer is for the shader */
#define RUN_ADDRESS(n)  (0x7ffffff000ull + (uint64_t)(n) * 0x100000000ull)

#define RUN_TEXEL_ADDRESS(n)    (0x1200000000ull + (uint64_t)(n) * 0x100000000ull)

/* every group of run->groups, one after the other; the instances of a group take turns at its barriers */
bool run_program(struct run *run);

/* `count` vertices from `first` on, for each of `instances`: program.vertex.words of each, one behind the other */
bool run_vertices(struct run *run, uint32_t first, uint32_t count, uint32_t first_instance, uint32_t instances, uint32_t *results);

/* what a fragment said of itself */
struct run_fragment {
	bool kept;
	uint32_t gave, depth, samples;  /* struct pvr_sim */
};

/* pixels from where a tile starts, width and height even, all inside of one triangle or with only those of `covered` */
struct run_area {
	uint32_t width, height;
	const uint32_t (*coefficient)[3];       /* program.fragment.coefficients of them */
	uint32_t *pixel;                        /* the storage of each, one behind the other */
	unsigned pixel_words;
	const bool *covered;                    /* or NULL */
	bool back;
	uint32_t layer;
	struct run_fragment *said;              /* of each, or NULL */
	uint32_t samples;       /* 0: an instance is a pixel. Else each sample of one has its own, one behind the other in what is above */
};
/* how far from the pixel's middle a sample is, and with ~0 what a triangle covers of it: made up */
void run_sample_place(uint32_t sample, float beside[2]);
bool run_fragments(struct run *run, const struct run_area *area);

/* what all of them have in common: memory of its own around a run, an instance with the driver's registers */
void run_begin(struct run *run);
void run_end(struct run *run);
void run_instance(struct run *run, struct pvr_sim *sim, uint32_t i);
void run_print(const struct pvr_program *program);

#endif /* PVR_NIR_RUN_H */
