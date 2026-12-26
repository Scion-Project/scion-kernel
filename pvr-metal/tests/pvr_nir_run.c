/* SPDX-License-Identifier: MIT-0 */
#include "pvr_nir_run.h"
#include "pvr_isa.h"
#include "pvr_layout.h"

#include "util/half_float.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RUN_GROUP_ADDRESS       0x9000000000ull
#define RUN_TABLES_ADDRESS      0xb0fffff000ull
#define RUN_CLUSTER             1u
#define RUN_SCRATCH_ADDRESS     0xa000000000ull
#define RUN_SCRATCH_STRIDE      0x200000u       /* a cluster's */
#define RUN_SCRATCH_SLOT        3u              /* the first task's */
#define RUN_SLOT                5u
/* where the states of images and samplers are, in the 16 bytes a handle counts */
#define RUN_STATE_ADDRESS       0xf000000000ull
#define RUN_SAMPLER_HANDLE(n)   (0x20u + (n))
#define RUN_FETCH_HANDLE        0x3fu
#define RUN_LEVELS              16u             /* a state for each level an image can have */
#define RUN_IMAGE_HANDLE(n)     (0x40u + PVR_IMAGE_HANDLES * RUN_LEVELS * (n))

static uint8_t *
run_memory(struct run *run, uint64_t address, unsigned bytes)
{
	uint64_t room = (uint64_t)run->program.group_bytes * RUN_GROUP_SLOTS;

	for (unsigned i = 0; i < RUN_BUFFERS; i++) {
		if (address >= RUN_ADDRESS(i) && address - RUN_ADDRESS(i) + bytes <= RUN_BYTES) {
			return run->buffer[i] + (address - RUN_ADDRESS(i));
		}
	}
	for (unsigned i = 0; i < RUN_TEXTURES; i++) {
		if (address >= RUN_TEXEL_ADDRESS(i) && address - RUN_TEXEL_ADDRESS(i) + bytes <= RUN_TEXELS) {
			return run->texels[i] + (address - RUN_TEXEL_ADDRESS(i));
		}
	}
	if (run->scratch != NULL && address >= RUN_SCRATCH_ADDRESS && address - RUN_SCRATCH_ADDRESS + bytes <= 2u * RUN_SCRATCH_STRIDE) {
		return run->scratch + (address - RUN_SCRATCH_ADDRESS);
	}
	if (address >= RUN_TABLES_ADDRESS && address - RUN_TABLES_ADDRESS + bytes <= run->program.table_bytes) {
		return (uint8_t *)run->program.tables + (address - RUN_TABLES_ADDRESS);
	}
	return address >= RUN_GROUP_ADDRESS && address - RUN_GROUP_ADDRESS + bytes <= room ? run->group_memory + (address - RUN_GROUP_ADDRESS) : NULL;
}

/* the state behind a handle, made when it is looked at. false: there is none, or none like that */
static bool
run_state(const struct run *run, uint32_t handle, uint32_t *word, unsigned bytes)
{
	struct pvr_image image;
	uint32_t level;

	if (handle == RUN_FETCH_HANDLE) {
		return bytes == PVR_SAMPLER_WORDS * 4u && pvr_sampler_state(&pvr_sampler_fetch, word);
	}
	if (handle >= RUN_SAMPLER_HANDLE(0) && handle < RUN_SAMPLER_HANDLE(RUN_TEXTURES)) {
		return bytes == PVR_SAMPLER_WORDS * 4u && pvr_sampler_state(&run->sampler[handle - RUN_SAMPLER_HANDLE(0)], word);
	}
	if (handle < RUN_IMAGE_HANDLE(0) || handle >= RUN_IMAGE_HANDLE(RUN_TEXTURES) || handle % PVR_IMAGE_HANDLES != 0 || bytes != PVR_IMAGE_WORDS * 4u) {
		return false;
	}
	handle = (handle - RUN_IMAGE_HANDLE(0)) / PVR_IMAGE_HANDLES;
	image = run->image[handle / RUN_LEVELS];
	level = handle % RUN_LEVELS;
	if (level != 0 && level >= image.level_count) {
		return false;
	}
	image.first_level += level;
	image.level_count -= level;
	return pvr_image_state(&image, word);
}

static bool
run_read(void *owner, uint64_t address, void *out, unsigned bytes)
{
	const uint8_t *from = run_memory(owner, address, bytes);

	if (address >= RUN_STATE_ADDRESS && address < RUN_STATE_ADDRESS + 0x1000u) {
		uint32_t word[PVR_IMAGE_WORDS] = { 0 };

		if (bytes > sizeof(word) || !run_state(owner, (uint32_t)(address - RUN_STATE_ADDRESS) >> 4, word, bytes)) {
			return false;
		}
		memcpy(out, word, bytes);
		return true;
	}
	if (from != NULL) {
		memcpy(out, from, bytes);
	}
	return from != NULL;
}

static bool
run_write(void *owner, uint64_t address, const void *in, unsigned bytes)
{
	uint8_t *to = run_memory(owner, address, bytes);

	if (to != NULL) {
		memcpy(to, in, bytes);
	}
	return to != NULL;
}

/* what a driver says of an image: PVR_SHARED_TEXTURE_SIZE */
static uint32_t
run_size(const struct run *run, uint32_t n, unsigned word)
{
	const struct pvr_image *image = &run->image[n];

	if (run->in_a_row[n] != 0) {
		return word == 0 ? run->in_a_row[n] : 1;
	}
	switch (word) {
	case 0: return pvr_level_side(image->width, image->first_level);
	case 1: return pvr_level_side(image->height, image->first_level);
	case 2: return image->type == PVR_IMAGE_3D ? pvr_level_side(image->depth, image->first_level) : image->layers;
	default: return image->level_count;
	}
}

static uint32_t
run_pack(const struct pvr_image *image, unsigned word)
{
	const struct pvr_pixel_info *info = pvr_pixel_info(image->pixel);

	return info == NULL ? PVR_PACK_NONE : word == 0 ? info->pack : info->srgb != 0;
}

static uint32_t
run_shared(const struct run *run, const struct pvr_shared *s, unsigned word)
{
	uint64_t address = s->kind == PVR_SHARED_GROUP_MEMORY ? RUN_GROUP_ADDRESS : s->kind == PVR_SHARED_SCRATCH ? RUN_SCRATCH_ADDRESS :
	    s->kind == PVR_SHARED_TABLES ? RUN_TABLES_ADDRESS : RUN_ADDRESS(s->index % RUN_BUFFERS);
	uint32_t bits;

	switch (s->kind) {
	case PVR_SHARED_NUMBER: return s->index;
	case PVR_SHARED_BUFFER_BYTES: return RUN_BYTES;
	case PVR_SHARED_GROUPS: return run->groups[word];
	case PVR_SHARED_GROUP_SIZE: return run->local[word];
	case PVR_SHARED_GRID: return run->groups[word] * run->local[word];
	case PVR_SHARED_FIRST_GROUP:            /* a whole grid; parts of one are the driver's test's (driver_test_grids.c) */
	case PVR_SHARED_FIRST_INSTANCE: return 0;
	case PVR_SHARED_SCRATCH_STRIDE: return RUN_SCRATCH_STRIDE;
	case PVR_SHARED_TEXTURE: return RUN_IMAGE_HANDLE(s->index);
	case PVR_SHARED_TEXTURE_SIZE: return run_size(run, s->index % RUN_TEXTURES, word);
	case PVR_SHARED_TEXTURE_PACK: return run_pack(&run->image[s->index % RUN_TEXTURES], word);
	case PVR_SHARED_SAMPLER: return RUN_SAMPLER_HANDLE(s->index);
	case PVR_SHARED_SAMPLER_FETCH: return RUN_FETCH_HANDLE;
	case PVR_SHARED_GROUP_BYTES: return run->program.group_bytes;
	case PVR_SHARED_BLEND_COLOR: memcpy(&bits, &run->blend[word], sizeof(bits)); return bits;
	case PVR_SHARED_BLEND_HALVES:
		return _mesa_float_to_half(run->blend[2 * word]) | (uint32_t)_mesa_float_to_half(run->blend[2 * word + 1]) << 16;
	default: return (uint32_t)(address >> (32 * word));
	}
}

void
run_instance(struct run *run, struct pvr_sim *sim, uint32_t i)
{
	sim->memory = (struct pvr_sim_memory){ run, run_read, run_write };
	sim->temps = run->program.temps;
	pvr_sim_reset(sim);
	for (unsigned i = 0; i < run->program.n_shared; i++) {
		const struct pvr_shared *s = &run->program.shared[i];

		for (unsigned w = 0; w < s->words; w++) {
			pvr_sim_give(&sim->shared[s->at + w], run_shared(run, s, w));
		}
	}
	pvr_sim_give(&sim->special[PVR_SPECIAL_CLUSTER], RUN_CLUSTER);
	pvr_sim_give(&sim->special[PVR_SPECIAL_GROUP], RUN_SLOT);
	pvr_sim_give(&sim->special[PVR_SPECIAL_INSTANCE], i % PVR_SIM_TASK);
	pvr_sim_give(&sim->special[PVR_SPECIAL_SCRATCH_SLOT], RUN_SCRATCH_SLOT + i / PVR_SIM_TASK);
	pvr_sim_give(&sim->special[PVR_SPECIAL_SCRATCH_BYTES], run->program.scratch_bytes);
}

static void
run_start(struct run *run, struct pvr_sim *sim, uint32_t i)
{
	uint32_t x = i % run->local[0], y = i / run->local[0] % run->local[1], z = i / run->local[0] / run->local[1];

	run_instance(run, sim, i);
	if (run->program.local_ids) {
		pvr_sim_give(&sim->input[0], x);
		pvr_sim_give(&sim->input[1], y | z << 16);
	}
}

/* each task as far as it gets, until all are at the end */
static bool
run_group(struct run *run, struct pvr_sim *sims, unsigned n)
{
	unsigned tasks = (n + PVR_SIM_TASK - 1u) / PVR_SIM_TASK, held = tasks;

	for (bool first = true; held != 0; first = false) {
		held = 0;
		for (unsigned t = 0; t < tasks; t++) {
			struct pvr_sim *task = &sims[t * PVR_SIM_TASK];
			unsigned with = t + 1u < tasks ? PVR_SIM_TASK : n - t * PVR_SIM_TASK;
			bool good = first ? pvr_sim_run_task(task, with, run->program.words, run->program.count) :
			    pvr_sim_go_on(task, with, run->program.words, run->program.count);

			if (!good) {
				run->wrong = task->wrong;
				return false;
			}
			held += task->held;
		}
		if (held != 0 && held != tasks) {
			run->wrong = "a part of the group waits, the rest is at the end";
			return false;
		}
	}
	return true;
}

void
run_begin(struct run *run)
{
	run->wrong = NULL;
	run->program.group_bytes += run->more_bytes;
	run->group_memory = calloc(run->program.group_bytes + 1u, RUN_GROUP_SLOTS);
	if (run->program.scratch_bytes != 0) {
		run->scratch = malloc(2u * RUN_SCRATCH_STRIDE);
		memset(run->scratch, 0xa7, 2u * RUN_SCRATCH_STRIDE);
	}
}

void
run_end(struct run *run)
{
	free(run->group_memory);
	run->group_memory = NULL;
	free(run->scratch);
	run->scratch = NULL;
}

bool
run_program(struct run *run)
{
	unsigned n = run->local[0] * run->local[1] * run->local[2];
	struct pvr_sim *sims = calloc(n, sizeof(sims[0]));
	bool good = true;

	run_begin(run);
	for (uint32_t g = 0; good && g < run->groups[0] * run->groups[1] * run->groups[2]; g++) {
		uint32_t id[3] = { g % run->groups[0], g / run->groups[0] % run->groups[1], g / run->groups[0] / run->groups[1] };

		if (run->program.group_bytes != 0) {
			memcpy(run->group_memory + run->program.group_bytes * (128u * RUN_CLUSTER + RUN_SLOT) + PVR_GROUP_ID, id, sizeof(id));
		}
		for (unsigned i = 0; i < n; i++) {
			run_start(run, &sims[i], i);
		}
		good = run_group(run, sims, n);
	}
	run_end(run);
	free(sims);
	return good;
}

void
run_print(const struct pvr_program *program)
{
	static const char *const kinds[] = { "FLOAT", "INTEGER", "BITS", "CONVERT", "MATH", "MEMORY", "FLOW", "MASK", "TEXTURE", "TEXEL",
	    "VARYING", "RESULT", "PIXEL", "LOAD" };
	struct pvr_instruction in;

	for (unsigned at = 0, n; at < program->count; at += n) {
		n = pvr_isa_decode(program->words + at, program->count - at, &in);
		if (n == 0) {
			fprintf(stderr, "%4u: %08x\n", at, program->words[at]);
			n = 1;
			continue;
		}
		fprintf(stderr, "%4u: %-7s", at, kinds[in.kind]);
		for (unsigned f = 0; f < PVR_FIELDS; f++) {
			if (in.field[f] != 0) {
				fprintf(stderr, " %u=%x", f, in.field[f]);
			}
		}
		fprintf(stderr, "\n");
	}
	for (unsigned i = 0; i < program->n_shared; i++) {
		fprintf(stderr, "shared %u: kind %u index 0x%x\n", program->shared[i].at, program->shared[i].kind, program->shared[i].index);
	}
}
