/* SPDX-License-Identifier: MIT-0 */
#include "pvr_bindings.h"

#include "hakios.pvr_scratch.h"
#include "pvr_room.h"

#include <string.h>

uint32_t
pvr_handle(uint64_t gpu)
{
	return pvr_room_offset(PVR_ROOM_STATES, gpu) >> 4;
}

static uint32_t
pvr_float_bits(float f)
{
	uint32_t u;

	memcpy(&u, &f, sizeof(u));
	return u;
}

/* the nearest half, to the even one of two; too large: infinity */
static uint32_t
pvr_half(float f)
{
	const uint32_t u = pvr_float_bits(f), sign = u >> 16 & 0x8000u;
	const uint32_t e = u >> 23 & 0xffu, m = u & 0x7fffffu;
	uint32_t cut, whole, half, rest;

	if (e == 0xff) {
		return sign | 0x7c00u | (m != 0 ? 0x200u : 0);
	}
	if (e < 102) {
		return sign;            /* below half of the least there is */
	}
	if (e >= 143) {
		return sign | 0x7c00u;
	}
	/* a half this small has no leading one of its own, and fewer bits */
	cut = e < 113 ? 126u - e : 13u;
	whole = m | 0x800000u;
	half = (e < 113 ? 0 : (e - 113u) << 10) + (whole >> cut);
	rest = whole & ((1u << cut) - 1);
	half += rest > 1u << (cut - 1) || (rest == 1u << (cut - 1) && (half & 1) != 0);
	return sign | half;
}

static void
pvr_shared_pair(uint32_t *word, uint64_t v)
{
	word[0] = (uint32_t)v;
	word[1] = (uint32_t)(v >> 32);
}

static void
pvr_shared_grid(uint32_t *word, const struct pvr_shared *s, const struct pvr_grid_words *grid)
{
	switch (s->kind) {
	case PVR_SHARED_GROUPS:
		memcpy(word, grid->groups, sizeof(grid->groups));
		break;
	case PVR_SHARED_GRID:
		memcpy(word, grid->instances, sizeof(grid->instances));
		break;
	case PVR_SHARED_FIRST_GROUP:
		memcpy(word, grid->first_group, sizeof(grid->first_group));
		break;
	case PVR_SHARED_FIRST_INSTANCE:
		memcpy(word, grid->first_instance, sizeof(grid->first_instance));
		break;
	case PVR_SHARED_GROUP_SIZE:
		memcpy(word, grid->size, sizeof(grid->size));
		break;
	case PVR_SHARED_GROUP_MEMORY:
		pvr_shared_pair(word, grid->group_memory);
		break;
	case PVR_SHARED_GROUP_BYTES:
		word[0] = grid->group_bytes;
		break;
	default:
		break;
	}
}

static void
pvr_shared_one(uint32_t *word, const struct pvr_shared *s, uint64_t tables, const struct pvr_bindings *b)
{
	const bool buffer = s->index < PVR_BUFFERS_MOST, texture = s->index < PVR_TEXTURES_MOST;

	switch (s->kind) {
	case PVR_SHARED_NUMBER:
		word[0] = s->index;
		break;
	case PVR_SHARED_BUFFER:
	case PVR_SHARED_CONSTANTS:
		pvr_shared_pair(word, buffer ? b->buffer[s->index] : 0);
		break;
	case PVR_SHARED_BUFFER_BYTES:
		word[0] = buffer ? b->buffer_bytes[s->index] : 0;
		break;
	case PVR_SHARED_TABLES:
		pvr_shared_pair(word, tables);
		break;
	case PVR_SHARED_SCRATCH:
		pvr_shared_pair(word, b->scratch);
		break;
	case PVR_SHARED_SCRATCH_STRIDE:
		word[0] = PVR71_SCRATCH_CLUSTER;
		break;
	case PVR_SHARED_TEXTURE:
		word[0] = texture ? b->texture[s->index].handle : 0;
		break;
	case PVR_SHARED_TEXTURE_SIZE:
		for (uint32_t i = 0; i < 4; i++) {
			word[i] = texture ? b->texture[s->index].size[i] : 0;
		}
		break;
	case PVR_SHARED_TEXTURE_PACK:
		for (uint32_t i = 0; i < 2; i++) {
			word[i] = texture ? b->texture[s->index].pack[i] : 0;
		}
		break;
	case PVR_SHARED_SAMPLER:
		word[0] = s->index < PVR_SAMPLERS_MOST ? b->sampler[s->index] : 0;
		break;
	case PVR_SHARED_SAMPLER_FETCH:
		word[0] = b->sampler_fetch;
		break;
	case PVR_SHARED_BLEND_COLOR:
		for (uint32_t i = 0; i < 4; i++) {
			word[i] = pvr_float_bits(b->blend_color[i]);
		}
		break;
	case PVR_SHARED_BLEND_HALVES:
		for (uint32_t i = 0; i < 2; i++) {
			word[i] = pvr_half(b->blend_color[2 * i]) | pvr_half(b->blend_color[2 * i + 1]) << 16;
		}
		break;
	default:
		break;
	}
}

void
pvr_shared_words(uint32_t *word, const struct pvr_program *program, uint64_t tables, const struct pvr_bindings *b,
    const struct pvr_grid_words *grid)
{
	memset(word, 0, program->shared_words * sizeof(*word));
	for (unsigned i = 0; i < program->n_shared; i++) {
		const struct pvr_shared *s = &program->shared[i];

		if (grid != NULL) {
			pvr_shared_grid(&word[s->at], s, grid);
		}
		pvr_shared_one(&word[s->at], s, tables, b);
	}
}
