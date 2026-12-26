/* SPDX-License-Identifier: MIT-0 */
/* The pixels of a picture: what a tile starts with, and how it gets into memory, as hakios.pvr_target.h describes it. */
#include "pvr_core_parts.h"

#include "hakios.pvr_target.h"
#include "hakios.pvr_user.h"
#include "pvr_fake.h"
#include "pvr_layout.h"
#include "pvr_sim.h"

#include <assert.h>              /* format_r11g11b10f.h wants it */

#include "util/format_r11g11b10f.h"
#include "util/format_srgb.h"
#include "util/half_float.h"

#include <stdlib.h>
#include <string.h>

#define PVR_CORE_LOCAL          0x800004000000019cull   /* a number into one of the end shader's three locals */
#define PVR_CORE_LOCAL_BITS     (1ull << 46 | 1ull << 48)
#define PVR_CORE_WAITS          0x8000021cu     /* until the store before has taken them */
#define PVR_CORE_MORE           0x000010aau     /* stores; another one follows */
#define PVR_CORE_LAST_ONE       0x000050aau
#define PVR_CORE_END            0x8000031cu
#define PVR_CORE_NOTHING        (1u << 14)      /* second local: no image */

/* one image a tile is stored to */
struct pvr_core_store {
	uint64_t va;
	uint32_t pack, word, srgb, swizzle[4], stride;
	bool normalised, halves, rows;
	uint32_t x, y;                          /* log2 of its sides, if it is not in rows */
};

/* -- what a tile starts with -- */

static void
pvr_core_start_quads(struct pvr_core_picture *p, const struct pvr_core_shader *shader, const struct pvr_core_shared *shared,
    uint32_t tile, uint32_t from)
{
	static const uint32_t none[1][3];
	struct pvr_sim *sims = pvr_core_sims(p->job.core, PVR_CORE_TASK);
	const struct pvr_core_job job = { p->job.core, p->pass->fragment_scratch };
	uint32_t pixel[PVR_CORE_TASK][PVR_CORE_PIXEL_WORDS];
	const uint32_t left = tile % p->tiles_x * PVR_CORE_TILE, top = tile / p->tiles_x * PVR_CORE_TILE;

	for (uint32_t i = 0; i < PVR_CORE_TASK; i++) {
		const uint32_t quad = (from + i) / 4;
		const uint32_t x = left + quad % (PVR_CORE_TILE / 2) * 2 + (i & 1), y = top + quad / (PVR_CORE_TILE / 2) * 2 + (i >> 1 & 1);

		pvr_core_instance(&job, &sims[i], shader, shared, 0, i);
		pvr_sim_give(&sims[i].special[PVR_SPECIAL_X], pvr_core_bits((float)x + 0.5f));
		pvr_sim_give(&sims[i].special[PVR_SPECIAL_Y], pvr_core_bits((float)y + 0.5f));
		pvr_sim_give(&sims[i].special[PVR_SPECIAL_LAYER], 0);
		pvr_sim_give(&sims[i].special[PVR_SPECIAL_SAMPLES], 1);
		for (unsigned k = 0; k < PVR_CORE_PIXEL_WORDS; k++) {
			pixel[i][k] = PVR_CORE_UNWRITTEN;
		}
		sims[i].coefficient = none;
		sims[i].coefficients = 0;
		sims[i].pixel = pixel[i];
		sims[i].pixel_words = p->pixel_words;
	}
	pvr_core_run(sims, PVR_CORE_TASK, shader);
	for (uint32_t i = 0; i < PVR_CORE_TASK; i++) {
		const uint32_t quad = (from + i) / 4;
		const uint32_t x = left + quad % (PVR_CORE_TILE / 2) * 2 + (i & 1), y = top + quad / (PVR_CORE_TILE / 2) * 2 + (i >> 1 & 1);

		if (sims[i].told || !sims[i].colored) {
			pvr_core_stop("a tile's start that gives it no colours", shader->pixel);
		}
		for (uint32_t k = 0; k < p->pixel_words && x < p->width && y < p->height; k++) {
			if ((shader->pixel >> k & 1) != 0) {
				p->pixel[(size_t)(y * p->width + x) * p->pixel_words + k] = pixel[i][k];
			}
		}
	}
}

void
pvr_core_tiles_begin(struct pvr_core_picture *p)
{
	const struct pvr_user_background *b = &p->pass->background;
	const size_t words = (size_t)p->width * p->height * p->pixel_words;
	static struct pvr_core_shared shared;
	struct pvr_core_shader shader;

	p->pixel = malloc(words * sizeof(p->pixel[0]) + 1);
	p->drawn = calloc((size_t)p->tiles_x * p->tiles_y, sizeof(p->drawn[0]));
	if (p->pixel == NULL || p->drawn == NULL) {
		pvr_core_stop("no memory for a picture", words);
	}
	for (size_t i = 0; i < words; i++) {
		p->pixel[i] = PVR_CORE_UNWRITTEN;
	}
	if (b->launch == 0) {
		return;
	}
	shader = pvr_core_launch(p->job.core, b->launch);
	pvr_core_loads(&shared, b->shared_registers, b->shared_code, b->shared_data, b->shared_data_words);
	for (uint32_t tile = 0; tile < p->tiles_x * p->tiles_y; tile++) {
		for (uint32_t from = 0; from < PVR_CORE_TILE * PVR_CORE_TILE; from += PVR_CORE_TASK) {
			pvr_core_start_quads(p, &shader, &shared, tile, from);
		}
	}
}

/* -- the shader at its end -- */

static bool
pvr_core_local(const uint32_t **w, uint32_t local[3])
{
	static const uint8_t place[32] = {
		16, 14, 13, 15, 17, 18, 28, 39, 41, 44, 43, 40, 38, 37, 36, 35, 30, 29, 26, 19, 21, 24, 23, 22, 20, 27, 25, 32,
		34, 33, 49, 51
	};
	const uint64_t op = (uint64_t)(*w)[1] << 32 | (*w)[0];
	uint64_t bits = 0;
	uint32_t number = 0;

	for (unsigned i = 0; i < 32; i++) {
		bits |= 1ull << place[i];
		number |= (uint32_t)(op >> place[i] & 1) << i;
	}
	if ((op & ~bits & ~PVR_CORE_LOCAL_BITS) != PVR_CORE_LOCAL) {
		return false;
	}
	local[(op >> 46 & 1) | (op >> 48 & 1) << 1] = number;
	*w += 2;
	return true;
}

static struct pvr_core_store
pvr_core_store(const struct pvr_core_picture *p, const uint32_t local[3])
{
	const uint32_t index = local[2] >> 2;
	const uint32_t *image = p->pass->end.image[index];
	struct pvr_core_store s = { .va = (uint64_t)(local[1] & 0x3fff) << 32 | local[0], .pack = local[1] >> 15 & 0x7f,
		.normalised = (local[1] >> 22 & 1) != 0, .word = local[1] >> 23 & 0x3f, .halves = (local[2] & 2) == 0 };

	if (index >= p->pass->end.images || (local[1] >> 29) != 0) {
		pvr_core_stop("a store to an image the job does not have, or of many samples", index);
	}
	s.srgb = image[0] >> 5 & 3;
	for (unsigned i = 0; i < 4; i++) {
		s.swizzle[i] = image[0] >> (10 + 3 * i) & 7;
	}
	s.rows = (image[0] >> 22 & 1) == 0;
	s.x = image[0] >> 24 & 0x1f;
	s.y = image[0] >> 29 | (image[1] & 3) << 3;
	s.stride = image[5] + 1;
	if (image[2] + 1 != p->height || image[3] + 1 != p->width || (image[0] & 0x3a0u & ~0x60u) != 0x100u) {
		pvr_core_stop("an image of another size than the picture", image[0]);
	}
	return s;
}

/* -- a pixel -- */

static uint32_t
pvr_core_half(const uint32_t *pixel, uint32_t part)
{
	return pixel[part / 2] >> (16 * (part & 1)) & 0xffff;
}

static uint32_t
pvr_core_part_bits(const struct pvr_core_store *s, const uint32_t *pixel, unsigned place, uint32_t most)
{
	const uint32_t part = s->swizzle[place];
	float f;

	if (part > 3) {
		return 0;
	}
	if (!s->halves) {
		const uint32_t byte = pixel[0] >> (8 * part) & 0xff;

		return most == 255 ? byte : (uint32_t)((float)byte / 255.0f * (float)most + 0.5f);
	}
	f = _mesa_half_to_float((uint16_t)pvr_core_half(pixel, part));
	f = !(f > 0) ? 0 : f > 1 ? 1 : f;
	if (s->srgb != 0 && part != 3) {
		f = util_format_linear_to_srgb_float(f);
	}
	return (uint32_t)(f * (float)most + 0.5f);
}

static float
pvr_core_part_float(const struct pvr_core_store *s, const uint32_t *pixel, unsigned place)
{
	return s->swizzle[place] > 3 ? 0 : _mesa_half_to_float((uint16_t)pvr_core_half(pixel, s->swizzle[place]));
}

/* bytes and words as they are */
static uint32_t
pvr_core_copy(uint8_t *to, const struct pvr_core_store *s, const uint32_t *pixel, uint32_t part, uint32_t parts)
{
	for (uint32_t i = 0; i < parts; i++) {
		if (s->swizzle[i] < 4) {
			memcpy(to + i * part, (const uint8_t *)pixel + s->swizzle[i] * part, part);
		} else {
			memset(to + i * part, 0, part);
		}
	}
	return part * parts;
}

static uint32_t
pvr_core_pack(uint8_t to[16], const struct pvr_core_store *s, const uint32_t *pixel)
{
	uint32_t word = 0;
	uint16_t half;

	switch ((enum pvr_pack)s->pack) {
	case PVR_PACK_8:
	case PVR_PACK_8_8:
	case PVR_PACK_8_8_8_8: {
		const uint32_t parts = s->pack == PVR_PACK_8 ? 1 : s->pack == PVR_PACK_8_8 ? 2 : 4;

		if (!s->normalised) {
			return pvr_core_copy(to, s, pixel, 1, parts);
		}
		for (uint32_t i = 0; i < parts; i++) {
			to[i] = (uint8_t)pvr_core_part_bits(s, pixel, i, 255);
		}
		return parts;
	}
	case PVR_PACK_10_10_10_2:
		for (uint32_t i = 0; i < 4; i++) {
			word |= pvr_core_part_bits(s, pixel, i, i == 3 ? 3 : 1023) << (10 * i);
		}
		memcpy(to, &word, 4);
		return 4;
	case PVR_PACK_5_6_5:
		half = (uint16_t)(pvr_core_part_bits(s, pixel, 0, 31) | pvr_core_part_bits(s, pixel, 1, 63) << 5 | pvr_core_part_bits(s, pixel, 2, 31) << 11);
		memcpy(to, &half, 2);
		return 2;
	case PVR_PACK_F11_F11_F10:
		word = float3_to_r11g11b10f((const float[3]){ pvr_core_part_float(s, pixel, 0), pvr_core_part_float(s, pixel, 1), pvr_core_part_float(s, pixel, 2) });
		memcpy(to, &word, 4);
		return 4;
	case PVR_PACK_F16:
	case PVR_PACK_16: return pvr_core_copy(to, s, pixel, 2, 1);
	case PVR_PACK_F16_F16:
	case PVR_PACK_16_16: return pvr_core_copy(to, s, pixel, 2, 2);
	case PVR_PACK_F16_F16_F16_F16:
	case PVR_PACK_16_16_16_16: return pvr_core_copy(to, s, pixel, 2, 4);
	case PVR_PACK_32: return pvr_core_copy(to, s, pixel, 4, 1);
	case PVR_PACK_32_32: return pvr_core_copy(to, s, pixel, 4, 2);
	case PVR_PACK_32_32_32_32: return pvr_core_copy(to, s, pixel, 4, 4);
	}
	pvr_core_stop("a way to pack a pixel that is not known", s->pack);
}

static enum pvr_pixel
pvr_core_pixel_of(uint32_t bytes)
{
	return bytes == 1 ? PVR_PIXEL_R8_UNORM : bytes == 2 ? PVR_PIXEL_RG8_UNORM : bytes == 4 ? PVR_PIXEL_RGBA8_UNORM :
	    bytes == 8 ? PVR_PIXEL_RGBA16_FLOAT : PVR_PIXEL_RGBA32_FLOAT;
}

static void
pvr_core_store_all(struct pvr_core_picture *p, const struct pvr_core_store *s)
{
	struct pvr_layout layout = { 0 };
	uint8_t packed[16] = { 0 };
	const uint32_t bytes = pvr_core_pack(packed, s, (const uint32_t[PVR_CORE_PIXEL_WORDS]){ 0 });

	if (s->word + (s->halves || bytes > 4 ? (bytes + 3) / 4 : 1) > p->pixel_words + 1 || (s->va & (s->rows ? PVR_ROWS_ALIGN - 1 : 3)) != 0) {
		pvr_core_stop("a store of words a pixel does not have, or to no such address", s->va);
	}
	if (!s->rows && !pvr_layout_make(&layout, pvr_core_pixel_of(bytes), (struct pvr_size){ 1u << s->x, 1u << s->y, 1 }, false, 1)) {
		pvr_core_stop("a store to an image that cannot be", s->va);
	}
	for (uint32_t y = 0; y < p->height; y++) {
		for (uint32_t x = 0; x < p->width; x++) {
			const uint64_t to = s->va + (s->rows ? (uint64_t)(y * s->stride + x) * bytes : pvr_layout_texel(&layout, 0, x, y, 0));
			uint8_t *at;

			if (!p->drawn[y / PVR_CORE_TILE * p->tiles_x + x / PVR_CORE_TILE] && (p->pass->flags & PVR_USER_EVERYWHERE) == 0) {
				continue;
			}
			pvr_core_pack(packed, s, &p->pixel[(size_t)(y * p->width + x) * p->pixel_words + s->word]);
			if ((at = pvr_fake_at(p->job.core->fake, to, bytes)) == NULL) {
				pvr_core_stop("a store where there is no memory", to);
			}
			memcpy(at, packed, bytes);
		}
	}
}

void
pvr_core_tiles_end(struct pvr_core_picture *p)
{
	const uint32_t *w = pvr_core_launch(p->job.core, p->pass->end.program).words;
	uint32_t local[3] = { 0 };
	bool more = true, several = w[0] == 0x0000025cu && w[1] == 0x83800000u;

	w += several ? 2 : 0;
	for (uint32_t i = 0; more; i++) {
		while (pvr_core_local(&w, local)) {
		}
		if ((*w == PVR_CORE_WAITS) != (i != 0)) {
			pvr_core_stop("a store that does not wait for the one before it", *w);
		}
		w += i != 0;
		if ((w[0] != PVR_CORE_MORE && w[0] != PVR_CORE_LAST_ONE) || w[1] != 0x21000030u || w[2] != 0x8000000eu) {
			pvr_core_stop("a tile's end that is not known", w[0]);
		}
		more = w[0] == PVR_CORE_MORE;
		w += 3;
		if (local[1] != PVR_CORE_NOTHING) {
			const struct pvr_core_store store = pvr_core_store(p, local);

			pvr_core_store_all(p, &store);
		}
	}
	w += several && w[0] == 0x0000025cu && w[1] == 0x93800000u ? 2 : 0;
	if (*w != PVR_CORE_END) {
		pvr_core_stop("a tile's end without an end", *w);
	}
	free(p->pixel);
	free(p->drawn);
}
